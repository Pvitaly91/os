#include "core/uifx.h"
#include "graphics/uifx_assets.h"

_Static_assert(sizeof(fx_glyphs)==256*9*14,"glyph table");
_Static_assert(sizeof(fx_icons22)==UIFX_ICON_COUNT*22*22 && sizeof(fx_icons44)==UIFX_ICON_COUNT*44*44,"icons");
_Static_assert(sizeof(fx_corner)==25 && sizeof(fx_ease)==256,"effects");

static const uint8_t* glyph(unsigned code){
    return fx_glyphs[code<256?code:'?'];
}
static const uint8_t* icon(unsigned id,unsigned size){
    if(id>=UIFX_ICON_COUNT)return 0;
    if(size==22)return fx_icons22[id];
    if(size==44)return fx_icons44[id];
    return 0;
}
static unsigned corner(unsigned x,unsigned y){
    return x<5 && y<5?fx_corner[y*5+x]:0;
}
static unsigned ease(unsigned elapsed,unsigned duration){
    if(elapsed>=duration)return 255;
    return fx_ease[(uint32_t)((uint64_t)elapsed*255u/duration)];
}
int uifx_main(UiFx* table){
    if(!table || table->abi!=OS_UIFX_ABI || table->bytes!=sizeof(*table))return 0;
    table->glyph=glyph;
    table->icon=icon;
    table->corner=corner;
    table->ease=ease;
    return 1;
}
