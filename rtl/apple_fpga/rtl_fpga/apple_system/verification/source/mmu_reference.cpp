#include "mmu_reference.h"

Mapping MmuReference::predict(const Request& r,
                              const boot_prom::Image& rom) const {
    const unsigned a=r.address;
    if (boot && r.read && a>=boot_prom::base)
        return {Owner::Boot,0,rom[a-boot_prom::base]};
    const unsigned bank=(!boot && aux==15) ? 1 : aux+1;
    if (a<0xc000) {
        bool use_aux=r.read ? ramrd : ramwr;
        // Ordered Apple address regions, not a copy of the RTL bit decoder.
        if (a<0x200) use_aux=altzp;
        else if (store80 && a>=0x400 && a<0x800) use_aux=page2;
        else if (store80 && hires && a>=0x2000 && a<0x4000) use_aux=page2;
        return {Owner::Memory,a+(use_aux ? bank*65536u : 0),{}};
    }
    if (a>=0xd000) {
        const bool use_ram=r.read ? lc_read : lc_write;
        if (!use_ram) {
            if (r.read) return {Owner::Memory,0x100000u+a,{}};
            return {Owner::Local,0,{}};
        }
        const unsigned offset=(a<0xe000 && lc_half==0) ? a-0x1000 : a;
        return {Owner::Memory,offset+(altzp ? bank*65536u : 0),{}};
    }
    if (a>=0xc100) {
        if (!r.read) return {Owner::Local,0,{}};
        const unsigned selected=a<0xc800 ? (a-0xc000)/256 : slot;
        if (intcx || (selected==3 && !slot3))
            return {Owner::Memory,0x100000u+a,{}};
        if (selected)
            return {Owner::Memory,0x100000u+selected*4096u+
                       (a<0xc800 ? a%256 : a-0xc000),{}};
        return {Owner::Local,0,uint8_t(0)};
    }
    // Only MMU-related status readbacks are scored here. Other I/O data
    // belongs to phases 2-4, but local ownership/completion is always scored.
    std::optional<uint8_t> value;
    if (r.read) {
        switch(a) {
        case 0xc011: value=lc_half ? 128 : 0; break;
        case 0xc012: value=lc_read ? 128 : 0; break;
        case 0xc013: value=ramrd ? 128 : 0; break;
        case 0xc014: value=ramwr ? 128 : 0; break;
        case 0xc015: value=intcx ? 128 : 0; break;
        case 0xc016: value=altzp ? 128 : 0; break;
        case 0xc017: value=slot3 ? 128 : 0; break;
        case 0xc018: value=store80 ? 128 : 0; break;
        case 0xc01c: value=page2 ? 128 : 0; break;
        case 0xc01d: value=hires ? 128 : 0; break;
        default: break;
        }
    }
    return {Owner::Local,0,value};
}

void MmuReference::commit(const Request& r) {
    const unsigned a=r.address;
    // State changes occur after the current transaction.
    if (a>=0xc100 && a<0xc800) slot=(a-0xc000)/256;
    else if (a==0xcfff) slot=0;
    if (!r.read) {
        switch (a) {
        case 0xc000: store80=false; break;
        case 0xc001: store80=true; break;
        case 0xc002: ramrd=false; break;
        case 0xc003: ramrd=true; break;
        case 0xc004: ramwr=false; break;
        case 0xc005: ramwr=true; break;
        case 0xc006: intcx=false; break;
        case 0xc007: intcx=true; break;
        case 0xc008: altzp=false; break;
        case 0xc009: altzp=true; break;
        case 0xc00a: slot3=false; break;
        case 0xc00b: slot3=true; break;
        case 0xc073: aux=r.data%16; break;
        case 0xc046: boot=false; break;
        default: break;
        }
    }
    switch(a) {
    case 0xc054: page2=false; break;
    case 0xc055: page2=true; break;
    case 0xc056: hires=false; break;
    case 0xc057: hires=true; break;
    default: break;
    }
    if (a>=0xc080 && a<0xc090) {
        // Inherited CPLD convention: both read and write accesses clock
        // the language card. A second odd access enables RAM writes;
        // any even access clears both stages. A2 is a mirror.
        const unsigned mode=a%4;
        lc_half=a<0xc088 ? 1 : 0;
        lc_read=(mode==0 || mode==3);
        if (mode==1 || mode==3) {
            lc_write=lc_prewrite;
            lc_prewrite=true;
        } else {
            lc_write=false;
            lc_prewrite=false;
        }
    }
}
