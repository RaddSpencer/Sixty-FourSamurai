// SS64 textured effects. Zero keeps the packet's original blend mode.
// Select by animation, material and owner. Both smoke and explosions are
// also used by other fighters. Projectiles can outlive the launching action.
#pragma once
namespace effect_alpha {
constexpr bool sequence(u32 model,u32 start,unsigned frames){
    return model>=start && model-start<frames*7 && (model-start)%7==0;
}
constexpr bool kazuki_fire(u32 model,u16 material){
    switch(material){
    case 0x8204: // Bursts, blast cores and the expanding flame cloud.
        return sequence(model,0x03D829,14) || sequence(model,0x03D899,14) ||
               sequence(model,0x03DAAD,5)  || sequence(model,0x03DC58,11);
    case 0x9226: // Fudo Geki fireball and its launch.
        return sequence(model,0x03D9E9,9) || sequence(model,0x03DB39,7);
    case 0x9206: return sequence(model,0x03DA28,17); // Stored flames
    case 0x9246: return sequence(model,0x03DAD0,7);  // Dai Enjo
    case 0x9266: return sequence(model,0x03DB6A,32); // Four variants of the same eight flame tiles
    case 0x934A: return sequence(model,0x07B2C7,13); // Enja awakening ring
    default: return false;
    }
}
// Sogetsu. Gekko (623+A/B) and the super reuse the same pillar tiles.
// Gekko still draws three tiles after the action returns to neutral, so
// only permit pillars in the verified super and Lotus Dance phases.
constexpr bool sogetsu_water(u32 model,u16 material,u16 action){
    if(action==0x855C || action==0x8569)return false; // Gekko and the 623+B followup
    switch(material){
    case 0x8205:
        if(sequence(model,0x005680,25))
            return action==0x8566 || action==0x8568 || action==0x856A;
        return sequence(model,0x0051FD,18) || // Tsukigakure
               sequence(model,0x005331,16) || sequence(model,0x00556F,5) || // floating orb
               sequence(model,0x0053F5,13) || sequence(model,0x005450,28) || // summon and stored orbs
               sequence(model,0x0055A7,9) || sequence(model,0x0055F4,20) || // Lotus Dance
               sequence(model,0x0057DE,20) || sequence(model,0x005886,12); // spray
    case 0x8204: return sequence(model,0x005592,2) || sequence(model,0x0055E6,2);
    case 0x8206: return sequence(model,0x00572F,25); // ground and aerial wave
    case 0x934A: return sequence(model,0x07B2C7,13); // blue awakening ring
    default: return false;
    }
}
static u8 select(u32 model,u16 flags,u16 material,u16 page){
    if(page!=0x4000 || (flags&8))return 0;
    static const bool ss64=!std::strcmp(g_game.rom_folder,"sams64");
    if(!ss64)return 0;
    const bool smoke=material==0x8204 &&
        (sequence(model,0x03D909,15) || sequence(model,0x03D980,15));
    const bool water=(model>=0x0051FD && model<=0x0058D3) || sequence(model,0x07B2C7,13);
    const bool fire=kazuki_fire(model,material);
    if(!smoke && !water && !fire)return 0;
    const unsigned side=(flags>>8)&1;
    const u32 base=0x8003DBD0u+side*0x2D8;
    const auto owner=hw_read8(base+3);
    if(water && owner==7){
        static const bool waterOn=!std::getenv("SS64_ORIGINAL_SOGETSU_WATER");
        const u16 action=u16(mem_r32(base+0x70));
        return waterOn && sogetsu_water(model,material,action) ? 199 : 0;
    }
    static const bool smokeOn=!std::getenv("SS64_ORIGINAL_SMOKE");
    static const bool fireOn=!std::getenv("SS64_ORIGINAL_KAZUKI_FIRE");
    constexpr u8 smokeOpacity=199; // 78%, independent of the trail slider
    constexpr u8 fireOpacity=199;
    if(smoke)return smokeOn && (owner==4 || owner==5) ? smokeOpacity : 0;
    return fire && fireOn && owner==6 ? fireOpacity : 0;
}
} // namespace effect_alpha
