// Developer-only adapter for the x64 FreeType 2 DLL shipped with QEMU.
// Use the public ABI prefixes up to Face.glyph and GlyphSlot.bitmap_top.
// Host platforms with FreeType development headers can omit UIFX_FT_DLL.
#pragma once
#include <windows.h>
typedef void* FT_Library;
typedef struct { unsigned rows, width; int pitch; unsigned char* buffer;
                 unsigned short num_grays; unsigned char pixel_mode,palette_mode; void* palette; } FT_Bitmap;
typedef struct {
    void* library; void* face; void* next;
    unsigned glyph_index; void* generic[2];
    long metrics[8], linearHoriAdvance, linearVertAdvance, advance[2];
    unsigned format;
    FT_Bitmap bitmap;
    int bitmap_left, bitmap_top;
} *FT_GlyphSlot;
typedef struct {
    long num_faces,face_index,face_flags,style_flags,num_glyphs;
    char* family_name; char* style_name;
    int num_fixed_sizes; void* available_sizes;
    int num_charmaps; void* charmaps;
    void* generic[2]; long bbox[4];
    unsigned short units_per_EM;
    short ascender,descender,height,max_advance_width,max_advance_height,underline_position,underline_thickness;
    FT_GlyphSlot glyph;
} *FT_Face;
#define FT_LOAD_RENDER 4
#define FT_LOAD_TARGET_LIGHT (1L << 16)
#define FT_PIXEL_MODE_GRAY 2
static int (*FT_Init_FreeType)(FT_Library*);
static void (*FT_Library_Version)(FT_Library,int*,int*,int*);
static int (*FT_New_Face)(FT_Library,const char*,long,FT_Face*);
static int (*FT_Set_Pixel_Sizes)(FT_Face,unsigned,unsigned);
static unsigned (*FT_Get_Char_Index)(FT_Face,unsigned long);
static int (*FT_Load_Char)(FT_Face,unsigned long,long);
static int (*FT_Done_Face)(FT_Face);
static int (*FT_Done_FreeType)(FT_Library);
static int bind_freetype(const char* fullpath) {
    HMODULE dll=LoadLibraryExA(fullpath,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!dll)return 0;
#define BIND(name) do { FARPROC p=GetProcAddress(dll,#name); if(!p)return 0; memcpy(&name,&p,sizeof(p)); } while(0)
    BIND(FT_Init_FreeType); BIND(FT_Library_Version); BIND(FT_New_Face);
    BIND(FT_Set_Pixel_Sizes); BIND(FT_Get_Char_Index); BIND(FT_Load_Char);
    BIND(FT_Done_Face); BIND(FT_Done_FreeType);
#undef BIND
    return 1;
}
