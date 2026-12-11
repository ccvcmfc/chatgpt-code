#ifndef NPZ_OUTPUT_H
#define NPZ_OUTPUT_H
#include <QImage>
#include <QPainter>
#include <QTransform>
#include <QPolygonF>
#include <QVector>
#include <QSaveFile>
#include <QtEndian>
#include <zlib.h>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <algorithm>
#include <new>

enum class NpzMode { Normal, AA, AACompress, Coverage, CoverageFloat };
inline bool npzIsCoverage(NpzMode m) { return m==NpzMode::Coverage || m==NpzMode::CoverageFloat; }
inline bool npzValidMode(NpzMode m) { return m==NpzMode::Normal || m==NpzMode::AA || m==NpzMode::AACompress || npzIsCoverage(m); }
inline bool npzValidOptions(NpzMode m,int t) { return npzValidMode(m) && t>=0 && t<=255 && (m==NpzMode::Coverage || t==255); }
inline quint8 npzThresholdValue(quint8 g,int t) { return g>t ? 255 : g; }

// Offset-free affine world transform; simple polygons with non-overlapping interiors.
class NpzCoverage {
    int w_=0,h_=0; bool active_=false,failed_=false;
    QTransform transform_; QVector<double> diff_; QVector<QPointF> points_;
    static bool valid(const QTransform& t) {
        return t.isAffine() && t.isInvertible() && std::isfinite(t.m11()) && std::isfinite(t.m12()) && std::isfinite(t.m21()) && std::isfinite(t.m22()) && std::isfinite(t.dx()) && std::isfinite(t.dy());
    }
    void accumulate(const QPointF* p,int count) {
        double orient=0; const QPointF origin=p[0];
        for(int i=0;i<count;++i) { const QPointF a=p[i]-origin,b=p[(i+1)%count]-origin; orient+=a.x()*b.y()-a.y()*b.x(); }
        if(orient==0) { return; }
        const double winding=orient>0?1.0:-1.0; const int stride=w_+1; double* base=diff_.data();
        for(int i=0;i<count;++i) {
            QPointF a=p[i],b=p[(i+1)%count]; if(a.y()==b.y()) { continue; }
            const double sign=(a.y()>b.y()?1.0:-1.0)*winding;
            if(a.y()>b.y()) { std::swap(a,b); }
            const int y0=int(std::floor(qBound(0.0,a.y(),double(h_))));
            const int y1=int(std::ceil(qBound(0.0,b.y(),double(h_))));
            if(y0>=y1) { continue; }
            if(a.x()==b.x()) {
                const double xx=a.x(); if(xx>=w_) { continue; }
                const int col=xx<=0?0:int(std::floor(xx));
                const double partial=xx<=0?1.0:col+1-xx;
                const double left=sign*partial,right=sign*(1.0-partial);
                for(int y=y0;y<y1;++y) {
                    double* row=base+y*stride+col;
                    const double h=qMin(b.y(),double(y+1))-qMax(a.y(),double(y));
                    row[0]+=h*left; if(col+1<w_) { row[1]+=h*right; }
                }
                continue;
            }
            const double slope=(b.x()-a.x())/(b.y()-a.y());
            for(int y=y0;y<y1;++y) {
                const double lo=qMax(a.y(),double(y)),hi=qMin(b.y(),double(y+1)); if(hi<=lo) { continue; }
                double u=lo==a.y()?a.x():a.x()+slope*(lo-a.y());
                double v=hi==b.y()?b.x():a.x()+slope*(hi-a.y());
                if(u>v) { std::swap(u,v); }
                const int first=int(std::floor(qBound(0.0,u,double(w_))));
                const int full=int(std::ceil(qBound(0.0,v,double(w_))));
                double* row=base+y*stride; const double signedH=sign*(hi-lo);
                if(full<w_) { row[full]+=signedH; }
                const double factor=v==u?0.0:signedH/(v-u);
                for(int x=first;x<full;++x) {
                    const double L=x,R=x+1; double area=0;
                    if(v==u) { area=signedH*qBound(0.0,R-u,1.0); }
                    else { const double l=qMin(v,L); if(l>u) { area+=l-u; }
                        const double m=qMax(u,L),n=qMin(v,R); if(n>m) { area+=(n-m)*(R-(m+n)*0.5); } area*=factor; }
                    row[x]+=area; row[x+1]-=area;
                }
            }
        }
    }
    template<class P> void polygon(const P* p,int n) {
        if(!active_||failed_||!p||n<3) { return; }
        points_.resize(n);
        for(int i=0;i<n;++i) { QPointF v=transform_.map(QPointF(p[i]));
            if(!std::isfinite(v.x())||!std::isfinite(v.y())||std::abs(v.x())>1e12||std::abs(v.y())>1e12) {failed_=true;return;} points_[i]=v; }
        accumulate(points_.constData(),n);
    }
    static quint8 quantize(double a) { return a<=0?0:a>=1?255:quint8(qMin(255,int(a*255.0+0.5+1e-10))); }
    template<class T,class Convert> bool finish(QVector<T>& out,Convert convert) {
        out.clear(); if(!active_) { return false; } active_=false; if(failed_) { return false; }
        try { out.resize(w_*h_); T* dst=out.data(); const double* src=diff_.constData();
            for(int y=0;y<h_;++y) { double a=0; const double* row=src+y*(w_+1);
                for(int x=0;x<w_;++x) { a+=row[x]; if(!std::isfinite(a)) {out.clear();return false;} *dst++=convert(a); } }
        } catch(const std::bad_alloc&) {out.clear();return false;} return true;
    }
public:
    bool begin(int w,int h,const QTransform& t) {
        active_=false;failed_=false;
        if(w<=0||h<=0||w==std::numeric_limits<int>::max()||qint64(w+1)*h>std::numeric_limits<int>::max()/int(sizeof(double))||!valid(t)) { return false; }
        try {diff_.resize((w+1)*h);diff_.fill(0.0);} catch(const std::bad_alloc&) {return false;}
        w_=w;h_=h;transform_=t;active_=true;return true;
    }
    bool begin(int w,int h,const QPainter* p) {if(!p||!p->isActive()){active_=false;return false;}return begin(w,h,p->worldTransform());}
    bool setTransform(const QTransform& t) {if(!active_||!valid(t)){failed_=true;return false;}transform_=t;return true;}
    void drawPolygon(const QPolygonF& p){polygon(p.constData(),p.size());}
    void drawPolygon(const QPointF* p,int n){polygon(p,n);}
    void drawPolygon(const QPoint* p,int n){polygon(p,n);}
    void drawRect(const QRectF& r){if(r.width()<=0||r.height()<=0){ return; }const QPointF p[]={r.topLeft(),QPointF(r.x()+r.width(),r.y()),QPointF(r.x()+r.width(),r.y()+r.height()),QPointF(r.x(),r.y()+r.height())};polygon(p,4);}
    void drawRects(const QRectF* p,int n){if(p){ for(int i=0;i<n;++i){ drawRect(p[i]); } }}
    void drawRects(const QRect* p,int n){if(p){ for(int i=0;i<n;++i){ drawRect(QRectF(p[i])); } }}
    bool end(QVector<quint8>& out){return finish(out,[](double a){return quantize(a);});}
    bool end(QVector<float>& out){return finish(out,[](double a){return float(qBound(0.0,a,1.0));});}
    void clear(){active_=false;failed_=false;QVector<double>().swap(diff_);QVector<QPointF>().swap(points_);}
};

// Streaming ZIP32 writer, one data.npy, C-order (channels,height,width).
class NpzWriter {
    static constexpr quint64 Limit=0xffffffffULL;
    struct State {
        QSaveFile file; z_stream z; bool initialized=false;
        int c=0,h=0,w=0,count=0,threshold=255; NpzMode mode=NpzMode::Normal;
        quint64 raw=0,compressed=0; quint32 crc=crc32(0L,Z_NULL,0);
        unsigned char out[65536],row[65536];
        explicit State(const QString& p):file(p){std::memset(&z,0,sizeof(z));file.setDirectWriteFallback(false);}
        ~State(){if(initialized){ deflateEnd(&z); }if(file.isOpen()){ file.cancelWriting(); }}
    };
    std::unique_ptr<State> s_;
    static void le16(QByteArray& b,int i,quint16 v){qToLittleEndian<quint16>(v,reinterpret_cast<uchar*>(b.data()+i));}
    static void le32(QByteArray& b,int i,quint32 v){qToLittleEndian<quint32>(v,reinterpret_cast<uchar*>(b.data()+i));}
    static bool writeAll(QSaveFile& f,const char* p,qint64 n){while(n>0){qint64 k=f.write(p,n);if(k<=0){ return false; }p+=k;n-=k;}return true;}
    int fail(int rc){cancel();return rc;}
    int feed(const unsigned char* p,unsigned n,bool finish=false){
        State& s=*s_; if(n){if(s.raw+n>=Limit){ return -2; }s.raw+=n;s.crc=crc32(s.crc,p,n);}
        s.z.next_in=const_cast<Bytef*>(p);s.z.avail_in=n;
        do {s.z.next_out=s.out;s.z.avail_out=sizeof(s.out);int rc=deflate(&s.z,finish?Z_FINISH:Z_NO_FLUSH);
            if(rc!=Z_OK&&rc!=Z_STREAM_END){ return -4; }unsigned k=sizeof(s.out)-s.z.avail_out;
            if(s.compressed+k>Limit-1-38-54-22){ return -2; }
            if(!writeAll(s.file,reinterpret_cast<const char*>(s.out),k)){ return -5; }s.compressed+=k;
            if(rc==Z_STREAM_END){ return finish?0:-4; }
        }while(finish||s.z.avail_in);return 0;
    }
    static QByteArray header(int c,int h,int w,bool f){
        QByteArray d="{'descr': '";d+=f?"<f4":"|u1";d+="', 'fortran_order': False, 'shape': (";
        d+=QByteArray::number(c)+", "+QByteArray::number(h)+", "+QByteArray::number(w)+"), }";
        d.append(QByteArray((16-(10+d.size()+1)%16)%16,' '));d.append('\n');
        QByteArray b("\x93NUMPY\x01\x00",8);b.append(char(d.size()&255));b.append(char((d.size()>>8)&255));b+=d;return b;
    }
    bool ready()const{return s_&&s_->count<s_->c;}
public:
    NpzWriter()=default;~NpzWriter(){cancel();} NpzWriter(const NpzWriter&)=delete;NpzWriter& operator=(const NpzWriter&)=delete;
    void cancel(){s_.reset();}
    int begin(const QString& path,int channels,int height,int width,NpzMode mode,int threshold=255){
        cancel();if(path.isEmpty()||channels<=0||height<=0||width<=0||!npzValidOptions(mode,threshold)){ return -1; }
        static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559,"IEEE float32 required");
        try {const bool f=mode==NpzMode::CoverageFloat;const QByteArray hdr=header(channels,height,width,f);
            const quint64 plane=quint64(height)*width;
            if(plane>(Limit-1-quint64(hdr.size()))/quint64(channels)/(f?4:1)){ return -2; }
            s_.reset(new State(path));s_->c=channels;s_->h=height;s_->w=width;s_->mode=mode;s_->threshold=threshold;
            if(!s_->file.open(QIODevice::WriteOnly)){ return fail(-5); }
            const QByteArray blank(38,'\0');if(!writeAll(s_->file,blank.constData(),blank.size())){ return fail(-5); }
            if(deflateInit2(&s_->z,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK){ return fail(-4); }
            s_->initialized=true;int rc=feed(reinterpret_cast<const uchar*>(hdr.constData()),unsigned(hdr.size()));return rc?fail(rc):0;
        }catch(const std::bad_alloc&){return fail(-7);}
    }
    int append(const QImage& image){
        if(!ready()||npzIsCoverage(s_->mode)||image.isNull()||image.format()!=QImage::Format_RGB32||image.width()!=s_->w||image.height()!=s_->h||image.paintingActive()){ return fail(-1); }
        const bool aa=s_->mode==NpzMode::AA;
        for(int y=0;y<s_->h;++y){const QRgb* src=reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for(int x=0;x<s_->w;){int n=qMin(65536,s_->w-x);
                if(aa){ for(int i=0;i<n;++i){ s_->row[i]=quint8(qRed(src[x+i])); } }
                else { for(int i=0;i<n;++i){ s_->row[i]=(src[x+i]&0x00ffffffU)?255:0; } }
                int rc=feed(s_->row,unsigned(n));if(rc){ return fail(rc); }x+=n;}}
        ++s_->count;return 0;
    }
    int append(const QVector<quint8>& data){
        if(!ready()||s_->mode!=NpzMode::Coverage||qint64(data.size())!=qint64(s_->w)*s_->h){ return fail(-1); }
        const int t=s_->threshold;const quint8* p=data.constData();
        for(int x=0;x<data.size();){int n=qMin(65536,data.size()-x);const uchar* src=p+x;
            if(t<254){for(int i=0;i<n;++i){ s_->row[i]=npzThresholdValue(src[i],t); }src=s_->row;}
            int rc=feed(src,unsigned(n));if(rc){ return fail(rc); }x+=n;}
        ++s_->count;return 0;
    }
    int append(const QVector<float>& data){
        if(!ready()||s_->mode!=NpzMode::CoverageFloat||qint64(data.size())!=qint64(s_->w)*s_->h){ return fail(-1); }
        const float* p=data.constData();
        for(int x=0;x<data.size();){int n=qMin(16384,data.size()-x);
            for(int i=0;i<n;++i){float v=p[x+i];if(!std::isfinite(v)||v<0||v>1){ return fail(-1); }quint32 bits;std::memcpy(&bits,&v,4);qToLittleEndian<quint32>(bits,s_->row+4*i);}
            int rc=feed(s_->row,unsigned(n*4));if(rc){ return fail(rc); }x+=n;}
        ++s_->count;return 0;
    }
    int end(){
        if(!s_||s_->count!=s_->c){ return fail(-1); }
        try {int rc=feed(Z_NULL,0,true);if(rc){ return fail(rc); }deflateEnd(&s_->z);s_->initialized=false;
            quint32 offset=quint32(38+s_->compressed);QByteArray local(30,'\0'),central(46,'\0'),ending(22,'\0'),name("data.npy");
            le32(local,0,0x04034b50);le16(local,4,20);le16(local,8,8);le32(local,14,s_->crc);le32(local,18,quint32(s_->compressed));le32(local,22,quint32(s_->raw));le16(local,26,8);
            le32(central,0,0x02014b50);le16(central,4,20);le16(central,6,20);le16(central,10,8);le32(central,16,s_->crc);le32(central,20,quint32(s_->compressed));le32(central,24,quint32(s_->raw));le16(central,28,8);
            le32(ending,0,0x06054b50);le16(ending,8,1);le16(ending,10,1);le32(ending,12,54);le32(ending,16,offset);local+=name;central+=name;
            if(!writeAll(s_->file,central.constData(),central.size())||!writeAll(s_->file,ending.constData(),ending.size())||!s_->file.seek(0)||!writeAll(s_->file,local.constData(),local.size())){ return fail(-5); }
            bool ok=s_->file.commit();cancel();return ok?0:-5;
        }catch(const std::bad_alloc&){return fail(-7);}
    }
};
// Writer: 0 success; -1 invalid input/state; -2 ZIP32 overflow;
// -4 compression; -5 I/O; -7 allocation.
#endif
