#include "core/uifx.h"
#include "graphics/uifx_assets.h"
#include "graphics/ui_icon_sources.h"
#include "graphics/ui_svg.h"
_Static_assert(sizeof(fx_glyphs)==256*9*14,"glyph table");
_Static_assert(sizeof(fx_corner)==25 && sizeof(fx_ease)==256,"effects");
_Static_assert(sizeof(ui_icon_sources)/sizeof(*ui_icon_sources)==UIFX_RESOURCE_COUNT,"registry");
enum { CacheBytes=8192, CacheEntries=32 };
static uint8_t arena[CacheBytes];
static struct { unsigned id,size; } cache[CacheEntries];
static unsigned used,entries;
static UiIconRead readIcon;
static UiIconStats counters;
static const uint8_t* glyph(unsigned code){return fx_glyphs[code<256?code:'?'];}
static void configure(UiIconRead read){
    readIcon=read;used=entries=0;counters=(UiIconStats){0};
}
static void stats(UiIconStats* out){if(out){*out=counters;out->bytes=used;}}
static const uint8_t* icon(unsigned id,unsigned size){
    if(id>=UIFX_RESOURCE_COUNT||size<UIFX_ICON_MIN||size>UIFX_ICON_MAX)return 0;
    unsigned offset=0;
    for(unsigned i=0;i<entries;++i){
        if(cache[i].id==id&&cache[i].size==size){++counters.hits;return arena+offset;}
        offset+=cache[i].size*cache[i].size;
    }
    ++counters.misses;
    const unsigned bytes=size*size;
    while(entries&&(used+bytes>CacheBytes||entries==CacheEntries)){
        unsigned old=cache[0].size*cache[0].size;
        used-=old;--entries;++counters.evictions;
        for(unsigned i=0;i<used;++i)arena[i]=arena[i+old];
        for(unsigned i=0;i<entries;++i)cache[i]=cache[i+1];
    }
    uint8_t* mask=arena+used;
    unsigned ok=0;
    if(readIcon){
        char svg[UIFX_SVG_LIMIT+1];
        unsigned n=readIcon(id,svg,UIFX_SVG_LIMIT);
        if(n&&n<=UIFX_SVG_LIMIT){
            unsigned i=0;while(i<n&&svg[i])++i;
            svg[n]=0;
            ok=i==n&&svg_render(svg,mask,size);
            if(ok)++counters.custom;else ++counters.invalid;
        }else if(n)++counters.invalid;
    }
    if(!ok){++counters.fallback;if(!svg_render(ui_icon_sources[id],mask,size))return 0;}

    cache[entries].id=id;cache[entries++].size=size;
    offset=used;used+=bytes;return arena+offset;
}
static const uint8_t* legacyIcon(unsigned id,unsigned size){
    return id<UIFX_ICON_COUNT&&(size==22||size==44)?icon(id,size):0;
}
static unsigned corner(unsigned x,unsigned y){return x<5&&y<5?fx_corner[y*5+x]:0;}
static unsigned ease(unsigned elapsed,unsigned duration){
    if(elapsed>=duration)return 255;
    return fx_ease[(uint32_t)((uint64_t)elapsed*255u/duration)];
}
int uifx_main(UiFx* table){
    if(!table)return 0;
    const int extended=table->abi==OS_UIFX_SVG_ABI&&table->bytes==sizeof(UiFx2);
    if(!extended&&(table->abi!=OS_UIFX_ABI||table->bytes!=sizeof(*table)))return 0;
    *table=(UiFx){OS_UIFX_ABI,sizeof(UiFx),glyph,extended?icon:legacyIcon,corner,ease};
    if(extended){UiFx2* f=(UiFx2*)table;f->configure=configure;f->stats=stats;}
    return 1;
}
