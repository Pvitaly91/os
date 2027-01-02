// Bounded integer renderer for the OS icon SVG profile. No heap, XML entities,
// external resources, transforms, strokes or floating-point support required.
#pragma once
#include <stdint.h>
#include "core/uifx.h"
typedef struct SvgEdge { int x,y,X,Y; } SvgEdge;
enum { SvgUnit=256, SvgExtent=24*SvgUnit, SvgEdges=96 };
static int svg_space(char c){return c==' '||c=='\r'||c=='\n'||c=='\t';}
static void svg_skip(const char** p){while(svg_space(**p))++*p;}
static int svg_token(const char** p,const char* s){
    const char* q=*p;
    while(*s && *q==*s){++q;++s;}
    if(*s)return 0;
    *p=q;return 1;
}
static int svg_num(const char** p,int* result){
    svg_skip(p);if(**p==','){++*p;svg_skip(p);}
    if(**p<'0'||**p>'9')return 0;
    unsigned n=0,f=0,d=1;
    do{n=n*10+(unsigned)(*(*p)++-'0');if(n>24)return 0;}while(**p>='0'&&**p<='9');
    if(**p=='.'){
        ++*p;if(**p<'0'||**p>'9')return 0;
        while(**p>='0'&&**p<='9'){if(d>=1000)return 0;d*=10;f=f*10+(unsigned)(*(*p)++-'0');}
    }
    n=n*SvgUnit+f*SvgUnit/d;if(n>SvgExtent)return 0;*result=(int)n;return 1;
}
static int svg_render(const char* p,uint8_t* pixels,unsigned size){
    SvgEdge edges[SvgEdges];unsigned count=0;
    int x=0,y=0,sx=0,sy=0,open=0;
    if(!p||!pixels||size<UIFX_ICON_MIN||size>UIFX_ICON_MAX)return 0;
    svg_skip(&p);
    if(!svg_token(&p,"<svg"))return 0;
    svg_skip(&p);
    if(svg_token(&p,"xmlns=\"http://www.w3.org/2000/svg\""))svg_skip(&p);
    if(!svg_token(&p,"viewBox=\"0 0 24 24\""))return 0;
    svg_skip(&p);if(!svg_token(&p,">"))return 0;svg_skip(&p);
    if(!svg_token(&p,"<path"))return 0;svg_skip(&p);
    if(!svg_token(&p,"fill-rule=\"evenodd\""))return 0;svg_skip(&p);
    if(!svg_token(&p,"d=\""))return 0;
    for(;;){
        int X=x,Y=y;svg_skip(&p);
        if(*p=='"')break;
        char op=*p;if(!op)return 0;++p;
        switch(op){
        case 'M':
            if(open||!svg_num(&p,&x)||!svg_num(&p,&y))return 0;
            sx=x;sy=y;open=1;continue;
        case 'L': if(!svg_num(&p,&X)||!svg_num(&p,&Y))return 0;break;
        case 'H': if(!svg_num(&p,&X))return 0;break;
        case 'V': if(!svg_num(&p,&Y))return 0;break;
        case 'Z': X=sx;Y=sy;break;
        default:return 0;
        }
        if(!open)return 0;
        if(x!=X||y!=Y){if(count==SvgEdges)return 0;edges[count++]=(SvgEdge){x,y,X,Y};}
        x=X;y=Y;if(op=='Z')open=0;
    }
    if(open||count<3)return 0;
    ++p;svg_skip(&p);if(!svg_token(&p,"/>"))return 0;
    svg_skip(&p);if(!svg_token(&p,"</svg>"))return 0;
    svg_skip(&p);if(*p)return 0;
    for(unsigned i=0;i<size*size;++i)pixels[i]=0;
    const unsigned samples=size*4;
    for(unsigned row=0;row<samples;++row){
        int cross[SvgEdges];unsigned n=0;
        const int Y=(int)((2*row+1)*SvgExtent/(2*samples));
        for(unsigned j=0;j<count;++j){
            const SvgEdge e=edges[j];
            if((Y>=e.y&&Y<e.Y)||(Y>=e.Y&&Y<e.y)){
                int X=e.x+(Y-e.y)*(e.X-e.x)/(e.Y-e.y);
                unsigned i=n++;
                while(i&&cross[i-1]>X){cross[i]=cross[i-1];--i;}
                cross[i]=X;
            }
        }
        unsigned k=0;
        for(unsigned col=0;col<samples;++col){
            const int X=(int)((2*col+1)*SvgExtent/(2*samples));
            while(k<n&&cross[k]<=X)++k;
            if(k&1)++pixels[(row/4)*size+col/4];
        }
    }
    unsigned ink=0;
    for(unsigned i=0;i<size*size;++i){ink+=pixels[i];pixels[i]=(uint8_t)((pixels[i]*255u+8)/16);}
    return ink!=0;
}
