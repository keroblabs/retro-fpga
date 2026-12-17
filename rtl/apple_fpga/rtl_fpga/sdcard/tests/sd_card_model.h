#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <stdexcept>
#include <vector>

// Pin-only, mode-0 media fixture. The faster SystemVerilog test separately
// exercises CRC corruption, protocol timeouts, and unsupported commands.
class SdCardModel {
public:
    using Sector = std::array<uint8_t, 512>;
    static constexpr uint32_t drive1 = 2048, stride = 65536, drive2 = drive1 + stride;
    static constexpr uint32_t partition2 = drive2 + stride;
    explicit SdCardModel(bool high_capacity) : high_capacity_(high_capacity) {
        auto& mbr = sectors[0];
        mbr[450] = 0xda;
        mbr[455] = 0x08;      // first partition LBA 2048
        mbr[460] = 0x02;      // first partition length 131072
        mbr[466] = 0x0c;
        mbr[471] = 0x08; mbr[472] = 0x02; // second partition LBA 133120
        mbr[510] = 0x55; mbr[511] = 0xaa;
    }

    std::map<uint32_t, Sector> sectors;
    std::vector<uint8_t> drive1_image; // optional read-only base; writes go to sectors
    std::vector<uint32_t> reads, writes;
    unsigned set_block_length = 0;

    bool pins(bool cs_n, bool sck, bool mosi) {
        if (cs_n) {
            if (!previous_cs_n_) {
                response_.clear();
                command_bytes_ = write_bytes_ = bits_ = rx_ = 0;
                writing_ = waiting_token_ = false;
            }
            miso_ = true;
        } else if (previous_cs_n_) {
            if (sck) throw std::runtime_error("SD chip selected while SCK high");
            tx_ = 0xff;
            miso_ = true;
        } else if (sck && !previous_sck_) {
            rx_ = uint8_t((rx_ << 1) | mosi);
            if (++bits_ == 8) receive(rx_);
        } else if (!sck && previous_sck_) {
            if (bits_ == 8) {
                bits_ = rx_ = 0;
                tx_ = 0xff;
                if (!response_.empty()) {
                    tx_ = response_.front();
                    response_.pop_front();
                }
            }
            miso_ = (tx_ & (0x80 >> bits_)) != 0;
        }
        previous_cs_n_ = cs_n;
        previous_sck_ = sck;
        return miso_;
    }

private:
    bool high_capacity_;
    bool previous_cs_n_ = true, previous_sck_ = false, miso_ = true;
    bool initialized_ = false, app_ = false, writing_ = false, waiting_token_ = false;
    unsigned bits_ = 0, command_bytes_ = 0, write_bytes_ = 0, init_ = 0;
    uint8_t rx_ = 0, tx_ = 0xff;
    uint32_t write_lba_ = 0;
    uint16_t received_crc_ = 0;
    std::array<uint8_t, 6> command_{};
    Sector incoming_{};
    std::deque<uint8_t> response_;

    static uint16_t crc16(const Sector& bytes) {
        uint16_t crc = 0;
        for (uint8_t byte : bytes) {
            crc ^= uint16_t(byte) << 8;
            for (int i = 0; i < 8; ++i)
                crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
        return crc;
    }

    Sector sector(uint32_t lba) const {
        const auto found = sectors.find(lba);
        if (found != sectors.end()) return found->second;
        Sector data{};
        const auto offset = uint64_t(lba - drive1) * data.size();
        if (lba >= drive1 && offset + data.size() <= drive1_image.size())
            for (size_t n = 0; n < data.size(); ++n) data[n] = drive1_image[offset + n];
        return data;
    }

    void receive(uint8_t byte) {
        if (writing_) {
            if (waiting_token_) {
                if (byte == 0xff) return;
                if (byte != 0xfe) throw std::runtime_error("wrong SD write token");
                waiting_token_ = false;
            } else if (write_bytes_ < incoming_.size()) {
                incoming_[write_bytes_++] = byte;
            } else if (write_bytes_++ == incoming_.size()) {
                received_crc_ = uint16_t(byte) << 8;
            } else {
                if ((received_crc_ | byte) != crc16(incoming_))
                    throw std::runtime_error("bad SD data CRC from the FPGA");
                sectors[write_lba_] = incoming_;
                writes.push_back(write_lba_);
                response_ = {0xff, 0x05, 0, 0, 0xff};
                writing_ = false;
            }
            return;
        }
        if (!command_bytes_ && (byte & 0xc0) != 0x40) return;
        command_[command_bytes_++] = byte;
        if (command_bytes_ != command_.size()) return;
        command_bytes_ = 0;

        uint64_t check = 0;
        for (unsigned i = 0; i < 5; ++i) check = (check << 8) | command_[i];
        check <<= 7;
        for (int i = 46; i >= 7; --i)
            if (check & (uint64_t{1} << i)) check ^= uint64_t{0x89} << (i - 7);
        if (command_[5] != ((check << 1) | 1))
            throw std::runtime_error("bad SD command CRC from the FPGA");

        const unsigned op = command_[0] & 63;
        const auto arg = uint32_t(command_[1]) << 24 | uint32_t(command_[2]) << 16 |
                         uint32_t(command_[3]) << 8 | command_[4];
        const bool prefixed = app_;
        app_ = op == 55;
        const auto r1 = uint8_t(initialized_ ? 0 : 1);
        response_ = {0xff};
        switch (op) {
        case 0: initialized_ = false; init_ = 0; response_.push_back(1); break;
        case 8:
            if (arg != 0x1aa) throw std::runtime_error("wrong CMD8 argument");
            response_ = {0xff, 1, 0, 0, 1, 0xaa}; break;
        case 55: response_.push_back(r1); break;
        case 41:
            if (!prefixed || arg != 0x40000000) throw std::runtime_error("bad ACMD41");
            initialized_ = ++init_ >= 3;
            response_.push_back(initialized_ ? 0 : 1); break;
        case 58:
            response_ = {0xff, r1, uint8_t(initialized_ ? (high_capacity_ ? 0xc0 : 0x80) : 0), 0xff, 0x80, 0}; break;
        case 16:
            if (high_capacity_ || arg != 512) throw std::runtime_error("wrong CMD16");
            ++set_block_length; response_.push_back(0); break;
        case 17: case 24: {
            if (!initialized_ || (!high_capacity_ && (!set_block_length || (arg & 511))))
                throw std::runtime_error("SD sector argument before initialization or unaligned");
            const auto lba = high_capacity_ ? arg : arg / 512;
            response_.push_back(0);
            if (op == 17) {
                reads.push_back(lba);
                const auto data = sector(lba);
                const auto crc = crc16(data);
                response_.push_back(0xff); response_.push_back(0xfe);
                response_.insert(response_.end(), data.begin(), data.end());
                response_.push_back(crc >> 8); response_.push_back(uint8_t(crc));
            } else {
                write_lba_ = lba; write_bytes_ = 0;
                writing_ = waiting_token_ = true;
            }
            break;
        }
        case 13: response_ = {0xff, r1, 0}; break;
        default: throw std::runtime_error("unexpected SD command in boot fixture");
        }
    }
};