#pragma once
#include "libs/svg_scene.hpp"

namespace os::svg {
// Coordinates on the output surface are in sixteenth-pixels. Four
// sub-samples on each axis produce a coverage mask for each scanline.
struct Viewport {
    const View& view;unsigned width,height;
    int rw,rh,ox,oy;
    Viewport(const View& v,unsigned w,unsigned h):view(v),width(w),height(h),rw(int(w)*16),rh(int(h)*16),ox(0),oy(0){
        if(!v.stretch){
            if(uint64_t(w)*unsigned(v.h)>uint64_t(h)*unsigned(v.w)){rw=product(rh,v.w,v.h);ox=(int(w)*16-rw)/2;}
            else {rh=product(rw,v.h,v.w);oy=(int(h)*16-rh)/2;}
        }
    }
    Point map(Point p)const{return {bounded(int64_t(product(p.x-view.x,rw,view.w))+ox),bounded(int64_t(product(p.y-view.y,rh,view.h))+oy)};}
};
struct Edge {Point a,b;bool drawn;uint8_t flags=0;};
struct Crossing {int x,delta;};
struct Workspace {
    Edge path[EdgeLimit],stroke[StrokeLimit];
    Crossing crossings[StrokeLimit];
    uint8_t row[photo::MaxSide];
};
inline bool equal(Point a,Point b){return a.x==b.x&&a.y==b.y;}
inline Point lerp(Point a,Point b,int i,int n){return {(a.x*(n-i)+b.x*i)/n,(a.y*(n-i)+b.y*i)/n};}
struct Geometry {
    Workspace& work;const Viewport& viewport;Transform transform;
    unsigned count=0,begin=0;Point current{},first{};bool active=false,failed=false;
    bool edge(Point a,Point b,bool drawn){
        a=viewport.map(apply(transform,a));b=viewport.map(apply(transform,b));
        if(equal(a,b))return true;
        if(count==EdgeLimit){failed=true;return false;}
        work.path[count++]={a,b,drawn};return true;
    }
    bool finish(bool drawn=false){
        if(active){
            active=false;const unsigned end=count;
            if(!edge(current,first,drawn))return false;
            const unsigned last=drawn?count:end;
            if(last>begin){work.path[begin].flags|=drawn?4:1;work.path[last-1].flags|=drawn?4:2;}
        }
        current=first;return true;
    }
    bool move(Point p){if(!finish())return false;current=first=p;begin=count;active=true;return true;}
    bool line(Point p){if(!active)return false;bool ok=edge(current,p,true);current=p;return ok;}
    bool quadratic(Point c,Point end){
        Point a=current;
        for(int i=1;i<=12;++i){Point p=lerp(lerp(a,c,i,12),lerp(c,end,i,12),i,12);if(!line(p))return false;}
        return true;
    }
    bool cubic(Point c,Point d,Point end){
        Point a=current;
        for(int i=1;i<=12;++i){Point p=lerp(lerp(lerp(a,c,i,12),lerp(c,d,i,12),i,12),lerp(lerp(c,d,i,12),lerp(d,end,i,12),i,12),i,12);if(!line(p))return false;}
        return true;
    }
};
inline bool coordinate(Span& s,Point& p,Point offset){
    int x,y;if(!number(s,x)||!number(s,y))return false;
    p={bounded(int64_t(x)+offset.x),bounded(int64_t(y)+offset.y)};return true;
}
inline unsigned isqrt(uint64_t n);
static constexpr Point angles[128]={{4096,0},{4091,201},{4076,401},{4052,601},{4017,799},{3973,995},{3920,1189},{3857,1380},{3784,1567},{3703,1751},{3612,1931},{3513,2106},{3406,2276},{3290,2440},{3166,2598},{3035,2751},{2896,2896},{2751,3035},{2598,3166},{2440,3290},{2276,3406},{2106,3513},{1931,3612},{1751,3703},{1567,3784},{1380,3857},{1189,3920},{995,3973},{799,4017},{601,4052},{401,4076},{201,4091},{0,4096},{-201,4091},{-401,4076},{-601,4052},{-799,4017},{-995,3973},{-1189,3920},{-1380,3857},{-1567,3784},{-1751,3703},{-1931,3612},{-2106,3513},{-2276,3406},{-2440,3290},{-2598,3166},{-2751,3035},{-2896,2896},{-3035,2751},{-3166,2598},{-3290,2440},{-3406,2276},{-3513,2106},{-3612,1931},{-3703,1751},{-3784,1567},{-3857,1380},{-3920,1189},{-3973,995},{-4017,799},{-4052,601},{-4076,401},{-4091,201},{-4096,0},{-4091,-201},{-4076,-401},{-4052,-601},{-4017,-799},{-3973,-995},{-3920,-1189},{-3857,-1380},{-3784,-1567},{-3703,-1751},{-3612,-1931},{-3513,-2106},{-3406,-2276},{-3290,-2440},{-3166,-2598},{-3035,-2751},{-2896,-2896},{-2751,-3035},{-2598,-3166},{-2440,-3290},{-2276,-3406},{-2106,-3513},{-1931,-3612},{-1751,-3703},{-1567,-3784},{-1380,-3857},{-1189,-3920},{-995,-3973},{-799,-4017},{-601,-4052},{-401,-4076},{-201,-4091},{0,-4096},{201,-4091},{401,-4076},{601,-4052},{799,-4017},{995,-3973},{1189,-3920},{1380,-3857},{1567,-3784},{1751,-3703},{1931,-3612},{2106,-3513},{2276,-3406},{2440,-3290},{2598,-3166},{2751,-3035},{2896,-2896},{3035,-2751},{3166,-2598},{3290,-2440},{3406,-2276},{3513,-2106},{3612,-1931},{3703,-1751},{3784,-1567},{3857,-1380},{3920,-1189},{3973,-995},{4017,-799},{4052,-601},{4076,-401},{4091,-201}};
inline unsigned direction(Point p){
    unsigned best=0;int64_t score=-(int64_t(1)<<62);
    for(unsigned i=0;i<128;++i){const auto a=angles[i];const int64_t dot=int64_t(a.x)*p.x+int64_t(a.y)*p.y;if(dot>score){score=dot;best=i;}}
    return best;
}
inline bool arcFlag(Span& s,bool& f){comma(s);if(s.peek()!='0'&&s.peek()!='1')return false;f=*s.p++=='1';return true;}
inline bool arc(Geometry& g,int rx,int ry,int degrees,bool large,bool sweep,Point end){
    if(!g.active)return false;
    if(equal(g.current,end))return true;
    rx=absolute(rx);ry=absolute(ry);if(!rx||!ry)return g.line(end);
    // SVG endpoint-to-center conversion in Q12, with a 128-angle table.
    // All intermediate coordinates are saturated and the endpoint is exact.
    constexpr int Q=4096;
    const int rotation=degrees%(360*Unit);
    const unsigned index=unsigned((rotation*128/(360*Unit)+128)%128);
    const auto cs=angles[index];
    const Point start=g.current;
    const int dx=(start.x-end.x)/2,dy=(start.y-end.y)/2;
    const Point local{bounded(int64_t(product(dx,cs.x,Q))+product(dy,cs.y,Q)),
        bounded(int64_t(product(-dx,cs.y,Q))+product(dy,cs.x,Q))};
    int u=product(local.x,Q,rx),v=product(local.y,Q,ry);
    auto norm=[&](){return int(isqrt(uint64_t(absolute(u))*unsigned(absolute(u))+uint64_t(absolute(v))*unsigned(absolute(v))));};
    int len=norm();
    if(len>Q){rx=product(rx,len,Q);ry=product(ry,len,Q);u=product(local.x,Q,rx);v=product(local.y,Q,ry);len=norm();}
    if(!len)return g.line(end);
    if(len>Q)len=Q;
    const int k=int(isqrt(unsigned(Q*Q-len*len)));
    const int sign=large==sweep?-1:1;
    const Point c{sign*product(v,k,len),-sign*product(u,k,len)};
    const int cx=product(c.x,rx,Q),cy=product(c.y,ry,Q);
    const Point center{bounded(int64_t((start.x+end.x)/2)+product(cx,cs.x,Q)-product(cy,cs.y,Q)),
        bounded(int64_t((start.y+end.y)/2)+product(cx,cs.y,Q)+product(cy,cs.x,Q))};
    const unsigned first=direction({u-c.x,v-c.y}),last=direction({-u-c.x,-v-c.y});
    unsigned distance=sweep?(last+128-first)%128:(first+128-last)%128;
    if(!distance&&large)distance=128;
    for(unsigned i=2;i<distance;i+=2){
        const auto a=angles[(sweep?first+i:first+128-i)%128];
        const int x=product(rx,a.x,Q),y=product(ry,a.y,Q);
        if(!g.line({bounded(int64_t(center.x)+product(x,cs.x,Q)-product(y,cs.y,Q)),
                   bounded(int64_t(center.y)+product(x,cs.y,Q)+product(y,cs.x,Q))}))return false;
    }
    return g.line(end);
}
inline Status pathData(Span s,Geometry& g){
    char command=0,previous=0;Point lastControl{};
    while(true){
        s.ws();if(s.empty())break;
        if(s.peek()==','){++s.p;s.ws();if(s.empty())return Status::Corrupt;}
        const char next=s.peek();
        if((next>='A'&&next<='Z')||(next>='a'&&next<='z')){command=next;++s.p;}
        if(!command)return Status::Corrupt;
        bool relative=command>='a'&&command<='z';
        char op=relative?char(command-'a'+'A'):command;
        const Point offset=relative?g.current:Point{},old=g.current;
        Point p{},c{},d{};bool ok=false;
        switch(op){
        case 'M':
            if(!coordinate(s,p,offset))return Status::Corrupt;
            ok=g.move(p);command=relative?'l':'L';break;
        case 'L':if(!coordinate(s,p,offset))return Status::Corrupt;ok=g.line(p);break;
        case 'H':
            if(!number(s,p.x))return Status::Corrupt;p.x=bounded(int64_t(p.x)+offset.x);p.y=old.y;ok=g.line(p);break;
        case 'V':
            if(!number(s,p.y))return Status::Corrupt;p.y=bounded(int64_t(p.y)+offset.y);p.x=old.x;ok=g.line(p);break;
        case 'C':
            if(!coordinate(s,c,offset)||!coordinate(s,d,offset)||!coordinate(s,p,offset))return Status::Corrupt;
            ok=g.active&&g.cubic(c,d,p);lastControl=d;break;
        case 'S':
            c=previous=='C'||previous=='S'?Point{bounded(int64_t(old.x)*2-lastControl.x),bounded(int64_t(old.y)*2-lastControl.y)}:old;
            if(!coordinate(s,d,offset)||!coordinate(s,p,offset))return Status::Corrupt;
            ok=g.active&&g.cubic(c,d,p);lastControl=d;break;
        case 'Q':
            if(!coordinate(s,c,offset)||!coordinate(s,p,offset))return Status::Corrupt;
            ok=g.active&&g.quadratic(c,p);lastControl=c;break;
        case 'T':
            c=previous=='Q'||previous=='T'?Point{bounded(int64_t(old.x)*2-lastControl.x),bounded(int64_t(old.y)*2-lastControl.y)}:old;
            if(!coordinate(s,p,offset))return Status::Corrupt;
            ok=g.active&&g.quadratic(c,p);lastControl=c;break;
        case 'A':{
            int rx,ry,rotation;bool large,sweep;
            if(!number(s,rx)||!number(s,ry)||!number(s,rotation)||rx<0||ry<0||
               !arcFlag(s,large)||!arcFlag(s,sweep)||!coordinate(s,p,offset))return Status::Corrupt;
            ok=arc(g,rx,ry,rotation,large,sweep,p);break;
        }
        case 'Z':ok=g.active&&g.finish(true);command=0;break;
        default:return Status::Unsupported;
        }
        if(!ok)return g.failed?Status::Limit:Status::Corrupt;previous=op;
    }
    return g.finish()?Status::Ok:Status::Limit;
}
static constexpr Point circlePoints[32]={{256,0},{251,50},{237,98},{213,142},{181,181},{142,213},{98,237},{50,251},{0,256},{-50,251},{-98,237},{-142,213},{-181,181},{-213,142},{-237,98},{-251,50},{-256,0},{-251,-50},{-237,-98},{-213,-142},{-181,-181},{-142,-213},{-98,-237},{-50,-251},{0,-256},{50,-251},{98,-237},{142,-213},{181,-181},{213,-142},{237,-98},{251,-50}};
inline bool ellipse(Geometry& g,int x,int y,int rx,int ry){
    for(unsigned i=0;i<32;++i){
        const auto c=circlePoints[i];Point p{bounded(int64_t(x)+product(rx,c.x,Unit)),bounded(int64_t(y)+product(ry,c.y,Unit))};
        if(!(i?g.line(p):g.move(p)))return false;
    }
    return g.finish(true);
}
inline Status geometry(const Tag& t,Geometry& g){
    if(t.name.is("path")){const auto* d=t.get("d");return d?pathData(*d,g):Status::Corrupt;}
    if(t.name.is("rect")){
        int x,y,w,h,rx,ry;
        if(!attr(t,"x",x)||!attr(t,"y",y)||!attr(t,"width",w)||!attr(t,"height",h)||
           !attr(t,"rx",rx)||!attr(t,"ry",ry,rx)||w<0||h<0||rx<0||ry<0)return Status::Corrupt;
        if(!t.get("rx"))rx=ry;if(!w||!h)return Status::Ok;
        if(rx>w/2)rx=w/2;if(ry>h/2)ry=h/2;
        if(rx&&ry){
            for(unsigned side=0;side<4;++side){
                const int cx=side==0||side==3?x+w-rx:x+rx,cy=side<2?y+h-ry:y+ry;
                for(unsigned i=0;i<=8;++i){
                    const auto c=circlePoints[(8*side+i+32)%32];Point p{bounded(int64_t(cx)+product(rx,c.x,Unit)),bounded(int64_t(cy)+product(ry,c.y,Unit))};
                    if(!((side||i)?g.line(p):g.move(p)))return Status::Limit;
                }
            }
        }else if(!g.move({x,y})||!g.line({bounded(int64_t(x)+w),y})||!g.line({bounded(int64_t(x)+w),bounded(int64_t(y)+h)})||
                 !g.line({x,bounded(int64_t(y)+h)}))return Status::Limit;
        return g.finish(true)?Status::Ok:Status::Limit;
    }
    if(t.name.is("circle")||t.name.is("ellipse")){
        int x,y,rx,ry;
        if(!attr(t,"cx",x)||!attr(t,"cy",y))return Status::Corrupt;
        if(t.name.is("circle")){if(!attr(t,"r",rx))return Status::Corrupt;ry=rx;}
        else if(!attr(t,"rx",rx)||!attr(t,"ry",ry))return Status::Corrupt;
        if(rx<0||ry<0)return Status::Corrupt;if(!rx||!ry)return Status::Ok;
        return ellipse(g,x,y,rx,ry)?Status::Ok:Status::Limit;
    }
    if(t.name.is("line")){
        Point a,b;if(!attr(t,"x1",a.x)||!attr(t,"y1",a.y)||!attr(t,"x2",b.x)||!attr(t,"y2",b.y))return Status::Corrupt;
        return g.move(a)&&g.line(b)&&g.finish()?Status::Ok:Status::Limit;
    }
    if(t.name.is("polygon")||t.name.is("polyline")){
        const auto* p=t.get("points");if(!p)return Status::Corrupt;Span s=*p;Point v{};
        s.ws();if(s.empty())return Status::Ok;if(!coordinate(s,v,{})||!g.move(v))return Status::Corrupt;
        while(true){s.ws();if(s.empty())break;if(!coordinate(s,v,{}))return Status::Corrupt;if(!g.line(v))return Status::Limit;}
        return g.finish(t.name.is("polygon"))?Status::Ok:Status::Limit;
    }
    return Status::Unsupported;
}
inline unsigned isqrt(uint64_t n){
    uint64_t root=0,bit=uint64_t(1)<<62;
    while(bit>n)bit>>=2;
    while(bit){if(n>=root+bit){n-=root+bit;root=(root>>1)+bit;}else root>>=1;bit>>=2;}
    return unsigned(root);
}
inline unsigned sampleIndex(int x,unsigned max){if(x<=2)return 0;const unsigned i=unsigned(x+1)/4;return i>max?max:i;}
inline uint32_t blend(uint32_t dst,uint32_t src,unsigned alpha){
    const unsigned inv=255-alpha;uint32_t v=0;
    for(unsigned shift=0;shift<24;shift+=8)v|=(((src>>shift&255)*alpha+(dst>>shift&255)*inv+127)/255)<<shift;
    return v;
}
struct Raster {
    Workspace& w;uint32_t* pixels;unsigned width,height,shapes=0;uint32_t work=0;
    static constexpr uint32_t WorkLimit=80u*1024*1024;
    bool spend(uint32_t n){if(n>WorkLimit-work)return false;work+=n;return true;}
    void span(int a,int b){
        unsigned first=sampleIndex(a,width*4),end=sampleIndex(b,width*4);
        while(first<end&&(first&3)){++w.row[first/4];++first;}
        while(end-first>=4){w.row[first/4]+=4;first+=4;}
        while(first<end){++w.row[first/4];++first;}
    }
    bool draw(const Edge* edges,unsigned n,uint32_t rgb,unsigned alpha,bool even){
        if(!n||!alpha||rgb==NoPaint)return true;
        int lx=edges[0].a.x,hx=lx,ly=edges[0].a.y,hy=ly;
        for(unsigned i=0;i<n;++i){
            for(unsigned j=0;j<2;++j){const auto p=j?edges[i].b:edges[i].a;if(p.x<lx)lx=p.x;if(p.x>hx)hx=p.x;if(p.y<ly)ly=p.y;if(p.y>hy)hy=p.y;}
        }
        if(hx<=0||hy<=0||lx>=int(width)*16||ly>=int(height)*16)return true;
        if(lx<0)lx=0;if(ly<0)ly=0;
        unsigned left=unsigned(lx)/16,right=unsigned(hx+15)/16,top=unsigned(ly)/16,bottom=unsigned(hy+15)/16;
        if(right>width)right=width;if(bottom>height)bottom=height;
        if(right<=left||bottom<=top)return true;
        if(!spend((bottom-top)*(right-left))||!spend((bottom-top)*n*4))return false;
        for(unsigned row=top;row<bottom;++row){
            memset(w.row,0,width);
            for(int dy=2;dy<16;dy+=4){
                const int y=int(row)*16+dy;unsigned count=0;
                for(unsigned i=0;i<n;++i){
                    const auto e=edges[i];
                    if(!((y>=e.a.y&&y<e.b.y)||(y>=e.b.y&&y<e.a.y)))continue;
                    int x=e.a.x+product(y-e.a.y,e.b.x-e.a.x,e.b.y-e.a.y);
                    unsigned j=count++;
                    while(j&&w.crossings[j-1].x>x){if(!spend(1))return false;w.crossings[j]=w.crossings[j-1];--j;}
                    w.crossings[j]={x,e.b.y>e.a.y?1:-1};
                }
                int previous=0,winding=0;
                for(unsigned i=0;i<count;++i){
                    auto c=w.crossings[i];
                    if(even?(winding&1):winding!=0)span(previous,c.x);
                    winding+=c.delta;previous=c.x;
                }
            }
            auto* out=pixels+row*width;
            for(unsigned x=left;x<right;++x)if(w.row[x])out[x]=blend(out[x],rgb,(unsigned(w.row[x])*alpha+8)/16);
        }
        return true;
    }
    bool strokeShape(const Geometry& g,const Paint& p){
        if(p.stroke==NoPaint||!p.strokeWidth||!p.strokeAlpha||!p.alpha)return true;
        // Stroke width scales with the geometric mean approximation (minimum
        // axis for nonuniform scaling). Round segment joins/caps are bounded.
        int sx=absolute(product(product(p.strokeWidth,g.transform.sx,Unit),g.viewport.rw,g.viewport.view.w));
        int sy=absolute(product(product(p.strokeWidth,g.transform.sy,Unit),g.viewport.rh,g.viewport.view.h));
        const int radius=(sx<sy?sx:sy)/2;
        if(radius<=0)return true;
        unsigned n=0;
        auto polygon=[&](const Point* points,unsigned count){
            if(count>StrokeLimit-n)return false;
            for(unsigned i=0;i<count;++i)w.stroke[n++]={points[i],points[(i+1)%count],true};
            return true;
        };
        auto disk=[&](Point c){
            Point points[8];
            for(unsigned i=0;i<8;++i){auto u=circlePoints[i*4];points[i]={c.x+product(radius,u.x,Unit),c.y+product(radius,u.y,Unit)};}
            return polygon(points,8);
        };
        for(unsigned i=0;i<g.count;++i){
            const auto e=w.path[i];if(!e.drawn)continue;
            const int dx=e.b.x-e.a.x,dy=e.b.y-e.a.y;
            const int len=int(isqrt(uint64_t(absolute(dx))*unsigned(absolute(dx))+uint64_t(absolute(dy))*unsigned(absolute(dy))));
            if(!len)continue;
            const int nx=product(dy,radius,len),ny=product(-dx,radius,len);
            Point a=e.a,b=e.b;
            if(p.cap==2){const int tx=product(dx,radius,len),ty=product(dy,radius,len);if(e.flags&1){a.x-=tx;a.y-=ty;}if(e.flags&2){b.x+=tx;b.y+=ty;}}
            const Point points[]={{a.x+nx,a.y+ny},{b.x+nx,b.y+ny},{b.x-nx,b.y-ny},{a.x-nx,a.y-ny}};
            if(!polygon(points,4)||((!(e.flags&1)||p.cap==1)&&!disk(e.a))||((e.flags&2)&&p.cap==1&&!disk(e.b)))return false;
        }
        return draw(w.stroke,n,p.stroke,p.strokeAlpha*p.alpha/255,false);
    }
    Status shape(const Tag& t,const Viewport& v,Paint p,Transform transform){
        if(++shapes>ShapeLimit)return Status::Limit;
        Geometry g{w,v,transform};const auto rc=geometry(t,g);
        if(rc!=Status::Ok)return rc;
        if(!draw(w.path,g.count,p.fill,p.fillAlpha*p.alpha/255,p.even)||!strokeShape(g,p))return Status::Limit;
        return Status::Ok;
    }
};
}
