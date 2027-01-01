// Host-only. Run with tools/uifx as working directory. Assets are byte arrays
// independent of the host pointer size, endianness, and CRT line endings.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/graphics/cyrillic_font.h"
#ifdef UIFX_FT_DLL
#include "freetype-dll.h"
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif
#ifndef UIFX_FONT_TEST
#include <plutovg.h>
#include <plutosvg.h>
#include <easing.h>
#endif

static void require(int ok,const char* msg) {
    if(!ok) { fprintf(stderr,"bake: %s\n",msg); exit(1); }
}

enum { W=9,H=14,CELL=W*H };
static uint8_t glyphs[256][CELL];
static void glyph(FT_Face face,unsigned code,unsigned cp) {
    require(FT_Get_Char_Index(face,cp)!=0,"missing codepoint");
    require(!FT_Load_Char(face,cp,FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT),"FT_Load_Char");
    FT_GlyphSlot slot=face->glyph;
    const FT_Bitmap* b=&slot->bitmap;
    require(b->pixel_mode==FT_PIXEL_MODE_GRAY && b->num_grays==256 && b->pitch>=(int)b->width,"invalid glyph mask");
    require(b->width<=W && b->rows<=H,"glyph exceeds cell");
    int left=slot->bitmap_left,top=11-slot->bitmap_top;
    if(left+(int)b->width>W)left=W-(int)b->width;
    if(top+(int)b->rows>H)top=H-(int)b->rows;
    if(left<0)left=0;
    if(top<0)top=0;
    memset(glyphs[code],0,CELL);
    for(unsigned y=0;y<b->rows;++y)
        memcpy(&glyphs[code][(top+y)*W+left],b->buffer+y*b->pitch,b->width);
    if(cp!=' '){
        unsigned partial=0;
        for(int i=0;i<CELL;++i)partial+=glyphs[code][i]>0 && glyphs[code][i]<255;
        require(partial!=0,"blank glyph or missing antialiasing");
        require(cp=='?' || memcmp(glyphs[code],glyphs['?'],CELL),"unexpected glyph fallback");
    }
}
static void bake_text(const char* filename) {
    FT_Library ft; FT_Face face; int a,b,c;
    require(!FT_Init_FreeType(&ft),"FT_Init_FreeType");
    FT_Library_Version(ft,&a,&b,&c);
    fprintf(stderr,"FreeType %d.%d.%d\n",a,b,c);
    require(!FT_New_Face(ft,filename,0,&face),"FT_New_Face");
    require(!FT_Set_Pixel_Sizes(face,14,13),"FT_Set_Pixel_Sizes");
    glyph(face,'?','?');
    for(unsigned i=0;i<256;++i)if(i!='?')memcpy(glyphs[i],glyphs['?'],CELL);
    for(unsigned cp=32;cp<=126;++cp)glyph(face,cp,cp);
    unsigned count=0;
    for(unsigned cp=0x400;cp<=0x4ff;++cp) {
        uint8_t code=encode_cyrillic((uint8_t)(0xc0|(cp>>6)),(uint8_t)(0x80|(cp&63)));
        if(!code)continue;
        require(code!=0xfa,"apostrophe slot collision");
        glyph(face,code,cp); ++count;
    }
    require(count==74,"unexpected Cyrillic repertoire");
    glyph(face,0xfa,0x2019);
    const uint8_t blank[CELL]={0};
    require(!memcmp(glyphs[' '],blank,CELL),"space must be blank");
    require(!memcmp(glyphs[255],glyphs['?'],CELL),"invalid fallback");
    FT_Done_Face(face);
    FT_Done_FreeType(ft);
    fprintf(stderr,"ASCII 95 + Cyrillic %u + U+2019; cell %dx%d\n",count,W,H);
}

#ifndef UIFX_FONT_TEST
static const char* names[]={"icons/drive.svg","icons/folder.svg","icons/file.svg","icons/settings.svg","icons/photo.svg"};
enum { ICONS=sizeof(names)/sizeof(*names) };
static uint8_t icons22[ICONS][22*22],icons44[ICONS][44*44],corner[25],ease[256];
static void sample(plutovg_surface_t* surface,uint8_t* out,int size) {
    require(surface!=NULL,"PlutoVG surface");
    int pitch=plutovg_surface_get_stride(surface);
    const uint8_t* pixels=plutovg_surface_get_data(surface);
    require(pixels!=NULL && pitch>=size*4,"surface bounds");
    unsigned partial=0,ink=0;
    for(int y=0;y<size;++y)for(int x=0;x<size;++x) {
        uint32_t argb;
        memcpy(&argb,pixels+y*pitch+4*x,4);
        unsigned alpha=argb>>24;
        out[y*size+x]=(uint8_t)alpha;
        partial+=alpha>0 && alpha<255;
        ink+=alpha==255;
    }
    require(partial && ink,"empty or non-antialiased vector mask");
    plutovg_surface_destroy(surface);
}
static void bake_shapes(void) {
    for(int i=0;i<ICONS;++i){
        plutosvg_document_t* doc=plutosvg_document_load_from_file(names[i],-1,-1);
        require(doc!=NULL,names[i]);
        sample(plutosvg_document_render_to_surface(doc,NULL,22,22,NULL,NULL,NULL),icons22[i],22);
        sample(plutosvg_document_render_to_surface(doc,NULL,44,44,NULL,NULL,NULL),icons44[i],44);
        plutosvg_document_destroy(doc);
    }
    plutovg_surface_t* surface=plutovg_surface_create(12,12);
    require(surface!=NULL,"corner surface");
    plutovg_canvas_t* canvas=plutovg_canvas_create(surface);
    require(canvas!=NULL,"corner canvas");
    plutovg_canvas_set_rgb(canvas,1,1,1);
    plutovg_canvas_round_rect(canvas,0,0,12,12,5,5);
    plutovg_canvas_fill(canvas);
    plutovg_canvas_destroy(canvas);
    sample(surface,corner,5);
    for(int i=0;i<256;++i){
        ease[i]=(uint8_t)(CubicEaseOut((AHFloat)i/255)*255+0.5);
        require(!i || ease[i]>=ease[i-1],"non-monotonic easing curve");
    }
    require(!ease[0] && ease[255]==255,"invalid easing endpoints");
}
static void emit(FILE* out,const char* name,const uint8_t* data,int n,int size) {
    fprintf(out,"static const uint8_t %s[%d]",name,n==1?size:n);
    if(n>1)fprintf(out,"[%d]",size);
    fputs("={\n",out);
    for(int j=0;j<n;++j) {
        if(n>1)fputc('{',out);
        for(int i=0;i<size;++i){
            if(i && i%36==0)fputc('\n',out);
            fprintf(out,"%u,",*data++);
        }
        if(n>1)fputs("},",out);
        fputc('\n',out);
    }
    fputs("};\n",out);
}
#endif
int main(int argc,char** argv) {
    require(argc>=3,"usage: bake <font.ttf> <uifx_assets.h> [FreeType.dll]");
#ifdef UIFX_FT_DLL
    require(argc==4 && bind_freetype(argv[3]),"load FreeType DLL and exports");
#endif
    bake_text(argv[1]);
#ifndef UIFX_FONT_TEST
    bake_shapes();
    FILE* out=fopen(argv[2],"wb");
    require(out!=NULL,"open generated header");
    fputs("// Generated by tools/uifx/bake.c. DejaVu license: GUI-FONT-LICENSE.txt\n#pragma once\n#include <stdint.h>\n",out);
    emit(out,"fx_glyphs",*glyphs,256,CELL);
    emit(out,"fx_icons22",*icons22,ICONS,22*22);
    emit(out,"fx_icons44",*icons44,ICONS,44*44);
    emit(out,"fx_corner",corner,1,25);
    emit(out,"fx_ease",ease,1,256);
    require(!ferror(out) && !fclose(out),"write generated header");
    fprintf(stderr,"UIFX read-only masks and easing bytes = %zu\n",sizeof(glyphs)+sizeof(icons22)+sizeof(icons44)+sizeof(corner)+sizeof(ease));
#endif
    return 0;
}
