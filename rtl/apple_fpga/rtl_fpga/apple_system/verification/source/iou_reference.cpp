#include "iou_reference.h"

void IouReference::commit(const Request& r) {
    // Explicit Apple switch pairs; read accesses to C00x are keyboard
    // accesses and must not change the write-only latch.
    if (!r.read) {
        switch(r.address) {
        case 0xc00c: col80=false; break;
        case 0xc00d: col80=true; break;
        case 0xc00e: altchar=false; break;
        case 0xc00f: altchar=true; break;
        default: break;
        }
    }
    switch(r.address) {
    case 0xc050: text=false; break;
    case 0xc051: text=true; break;
    case 0xc052: mixed=false; break;
    case 0xc053: mixed=true; break;
    case 0xc058: annunciator[0]=false; break;
    case 0xc059: annunciator[0]=true; break;
    case 0xc05a: annunciator[1]=false; break;
    case 0xc05b: annunciator[1]=true; break;
    case 0xc05c: annunciator[2]=false; break;
    case 0xc05d: annunciator[2]=true; break;
    case 0xc05e: annunciator[3]=false; break;
    case 0xc05f:
        if (!annunciator[3]) rgb_mode=uint8_t(((rgb_mode<<1)|unsigned(col80))&3u);
        annunciator[3]=true;
        break;
    default: break;
    }
    if (r.address>=0xc020 && r.address<=0xc02f) cassette=!cassette;
    if (r.address>=0xc030 && r.address<=0xc03f) speaker=!speaker;
}

std::optional<uint8_t> IouReference::read_value(const Request& r,bool blank,
                                                  bool cassette_in) const {
    const unsigned a=r.address;
    if (!r.read || a<0xc000 || a>=0xc100) return {};
    const auto status=[](bool state)->uint8_t {return state?0x80:0;};
    switch(a) {
    case 0xc019: return status(!blank);
    case 0xc01a: return status(text);
    case 0xc01b: return status(mixed);
    case 0xc01e: return status(altchar);
    case 0xc01f: return status(col80);
    case 0xc07f: return status(annunciator[3]);
    case 0xc060: case 0xc068: return status(cassette_in);
    default: break;
    }
    if(a>=0xc011 && a<=0xc018) return {}; // Phase 1 status
    if(a==0xc01c || a==0xc01d) return {};
    // Paddles are time-dependent; their data is covered in Phase 4.
    if((a>=0xc064 && a<=0xc067) || (a>=0xc06c && a<=0xc06f)) return {};
    // Mailbox and SD registers are stateful and scored by their directed tests.
    if(a>=0xc0f1 && a<=0xc0fc) return {};
    // The existing simplified IOU returns zero for idle keyboard/buttons
    // and all otherwise unclaimed local reads (not a floating bus model).
    return uint8_t(0);
}

uint16_t IouReference::outputs(const MmuReference& mmu) const {
    // Explicit expected exported pin values. PAGE2 is masked only at
    // the video interface; the MMU and C01C retain the raw switch.
    const bool video_page=mmu.store80 ? false : mmu.page2;
    const bool double_width=col80 && (!mmu.hires || !annunciator[3]);
    const bool color=!double_width || (rgb_mode!=0);
    const std::array<bool,14> pins{
        text,mixed,video_page,mmu.hires,altchar,col80,double_width,color,
        annunciator[0],annunciator[1],annunciator[2],annunciator[3],
        cassette,speaker
    };
    uint16_t mask=0;
    for(unsigned i=0;i<pins.size();++i) if(pins[i]) mask|=uint16_t(1u<<i);
    return mask;
}
