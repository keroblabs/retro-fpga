#include "network_clock.h"
#include <stdio.h>

bool network_clock_sync(network_clock_t *clock, uint64_t now_us,
                        uint32_t ntp_seconds, uint32_t ntp_fraction)
{
    // NTP era unfolding: MSB set denotes era 0; otherwise era 1. For
    // contemporary dates this covers 1968..2104, including the 2036 wrap.
    const uint64_t full=ntp_seconds+(ntp_seconds<UINT32_C(0x80000000)?
                                   UINT64_C(4294967296):0);
    const uint64_t unix_sec=full-UINT64_C(2208988800);
    // Reject zero/bogus historical samples; zero wire timestamp is invalid.
    if ((!ntp_seconds && !ntp_fraction) || full<UINT64_C(2208988800) ||
        unix_sec<UINT64_C(1577836800)) return false;
    clock->utc_us=unix_sec*1000000u+((uint64_t)ntp_fraction*1000000u>>32);
    clock->anchor_us=now_us;
    clock->valid=true;
    return true;
}

bool network_clock_read(const network_clock_t *clock, uint64_t now_us,
                        uint64_t *unix_us)
{
    if (!clock->valid || now_us<clock->anchor_us) return false;
    *unix_us=clock->utc_us+(now_us-clock->anchor_us);
    return true;
}

static bool leap(unsigned year)
{
    return year%4==0 && (year%100!=0 || year%400==0);
}

void network_clock_calendar(uint64_t unix_us, network_calendar_t *calendar)
{
    const uint64_t seconds=unix_us/1000000u;
    uint64_t days=seconds/86400u;
    const unsigned weekday=(unsigned)((days+4u)%7u); // 1970-01-01 Thursday
    unsigned year=1970, month=1;
    // Valid sample dates are limited by the NTP era policy. Gregorian
    // conversion is independent of libc time_t width and local timezone.
    while (days>=365u+leap(year)) days-=365u+leap(year++);
    const unsigned lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
    while (month<12 && days>=lengths[month-1]+(month==2 && leap(year))) {
        days-=lengths[month-1]+(month==2 && leap(year));
        month++;
    }
    *calendar=(network_calendar_t){year,month,(unsigned)days+1,weekday,
         (unsigned)(seconds/3600u%24u),(unsigned)(seconds/60u%60u),(unsigned)(seconds%60u)};
}

void network_clock_format(uint64_t unix_us, char *out, size_t size)
{
    network_calendar_t c;
    network_clock_calendar(unix_us,&c);
    snprintf(out,size,"%04u-%02u-%02u %02u:%02u:%02u UTC",
             c.year,c.month,c.day,c.hour,c.minute,c.second);
}
