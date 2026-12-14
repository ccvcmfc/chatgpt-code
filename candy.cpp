#ifndef NPZ_OUTPUT_H
#define NPZ_OUTPUT_H
#include <QImage>
#include <QPainter>
#include <QTransform>
#include <QPolygonF>
#include <vector>
#include <cstdint>
#include <cstddef>
#include <stdexcept>
#include <QSaveFile>
#include <QtEndian>
#include <zlib.h>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <algorithm>
#include <new>

template<class T>
inline T npzClamp(T low,T value,T high) {
    return std::min(high,std::max(low,value));
}

enum class NpzMode { Normal, AA, AACompress, DensityGrey, Density };
inline bool npzIsDensity(NpzMode m) { return m==NpzMode::DensityGrey || m==NpzMode::Density; }
inline bool npzValidMode(NpzMode m) { return m==NpzMode::Normal || m==NpzMode::AA || m==NpzMode::AACompress || npzIsDensity(m); }
inline bool npzValidOptions(NpzMode mode,int threshold) {
    if (!npzValidMode(mode)) {
        return false;
    }
    if (mode==NpzMode::DensityGrey) {
        return threshold>=0 && threshold<=255;
    }
    return true;
}
inline uint8_t npzThresholdValue(uint8_t g,int t) { return g>t ? 255 : g; }

// Offset-free affine world transform; simple polygons with non-overlapping interiors.
class NpzDensity {
    int w_=0,h_=0; bool active_=false,failed_=false;
    QTransform transform_;
    std::vector<double> diff_;
    std::vector<QPointF> points_;
    std::vector<uint8_t> data_;
    std::vector<float> floatData_;
    NpzMode mode_=NpzMode::DensityGrey;
    bool complete_=false;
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
            const int y0=int(std::floor(npzClamp(0.0,a.y(),double(h_))));
            const int y1=int(std::ceil(npzClamp(0.0,b.y(),double(h_))));
            if(y0>=y1) { continue; }
            if(a.x()==b.x()) {
                const double xx=a.x(); if(xx>=w_) { continue; }
                const int col=xx<=0?0:int(std::floor(xx));
                const double partial=xx<=0?1.0:col+1-xx;
                const double left=sign*partial,right=sign*(1.0-partial);
                for(int y=y0;y<y1;++y) {
                    double* row=base+std::size_t(y)*stride+col;
                    const double h=std::min(b.y(),double(y+1))-std::max(a.y(),double(y));
                    row[0]+=h*left; if(col+1<w_) { row[1]+=h*right; }
                }
                continue;
            }
            const double slope=(b.x()-a.x())/(b.y()-a.y());
            for(int y=y0;y<y1;++y) {
                const double lo=std::max(a.y(),double(y)),hi=std::min(b.y(),double(y+1)); if(hi<=lo) { continue; }
                double u=lo==a.y()?a.x():a.x()+slope*(lo-a.y());
                double v=hi==b.y()?b.x():a.x()+slope*(hi-a.y());
                if(u>v) { std::swap(u,v); }
                const int first=int(std::floor(npzClamp(0.0,u,double(w_))));
                const int full=int(std::ceil(npzClamp(0.0,v,double(w_))));
                double* row=base+std::size_t(y)*stride; const double signedH=sign*(hi-lo);
                if(full<w_) { row[full]+=signedH; }
                const double factor=v==u?0.0:signedH/(v-u);
                for(int x=first;x<full;++x) {
                    const double L=x,R=x+1; double area=0;
                    if(v==u) { area=signedH*npzClamp(0.0,R-u,1.0); }
                    else { const double l=std::min(v,L); if(l>u) { area+=l-u; }
                        const double m=std::max(u,L),n=std::min(v,R); if(n>m) { area+=(n-m)*(R-(m+n)*0.5); } area*=factor; }
                    row[x]+=area; row[x+1]-=area;
                }
            }
        }
    }
    template<class P> void polygon(const P* p,int n) {
        if(!active_||failed_||!p||n<3) { return; }
        try {
            points_.resize(n);
        } catch (const std::bad_alloc&) {
            failed_=true;
            return;
        } catch (const std::length_error&) {
            failed_=true;
            return;
        }
        for(int i=0;i<n;++i) { QPointF v=transform_.map(QPointF(p[i]));
            if(!std::isfinite(v.x())||!std::isfinite(v.y())||std::abs(v.x())>1e12||std::abs(v.y())>1e12) {failed_=true;return;} points_[i]=v; }
        accumulate(points_.data(),n);
    }
    static uint8_t quantize(double a) { return a<=0?0:a>=1?255:uint8_t(std::min(255,int(a*255.0+0.5+1e-10))); }
    template<class T,class Convert>
    bool finish(std::vector<T>& out,Convert convert) {
        T* dst=out.data();
        const double* src=diff_.data();
        for (int y=0;y<h_;++y) {
            double a=0;
            const double* row=src+std::size_t(y)*(w_+1);
            for (int x=0;x<w_;++x) {
                a+=row[x];
                if (!std::isfinite(a)) {
                    return false;
                }
                *dst++=convert(a);
            }
        }
        return true;
    }
public:
    bool begin(int w,int h,const QTransform& t,NpzMode mode) {
        active_=false;
        failed_=false;
        complete_=false;
        if (w<=0 || h<=0 || w==std::numeric_limits<int>::max() ||
            !npzIsDensity(mode) || !valid(t)) {
            return false;
        }
        const uint64_t count=uint64_t(w)*h;
        const uint64_t diffCount=uint64_t(w+1)*h;
        if (diffCount>diff_.max_size() ||
            (mode==NpzMode::DensityGrey && count>data_.max_size()) ||
            (mode==NpzMode::Density && count>floatData_.max_size())) {
            return false;
        }
        try {
            diff_.reserve(std::size_t(diffCount));
            diff_.resize(std::size_t(diffCount));
            std::fill(diff_.begin(),diff_.end(),0.0);
            if (mode==NpzMode::DensityGrey) {
                std::vector<float>().swap(floatData_);
                data_.reserve(std::size_t(count));
                data_.resize(std::size_t(count));
            } else {
                std::vector<uint8_t>().swap(data_);
                floatData_.reserve(std::size_t(count));
                floatData_.resize(std::size_t(count));
            }
            points_.reserve(16);
        } catch (const std::bad_alloc&) {
            return false;
        } catch (const std::length_error&) {
            return false;
        }
        w_=w;
        h_=h;
        transform_=t;
        mode_=mode;
        active_=true;
        return true;
    }
    bool begin(int w,int h,const QPainter* p,NpzMode mode) {
        if (!p || !p->isActive()) {
            active_=false;
            complete_=false;
            return false;
        }
        return begin(w,h,p->worldTransform(),mode);
    }
    bool setTransform(const QTransform& t) {if(!active_||!valid(t)){failed_=true;return false;}transform_=t;return true;}
    void drawPolygon(const QPolygonF& p){polygon(p.constData(),p.size());}
    void drawPolygon(const QPointF* p,int n){polygon(p,n);}
    void drawPolygon(const QPoint* p,int n){polygon(p,n);}
    void drawRect(const QRectF& r){if(r.width()<=0||r.height()<=0){ return; }const QPointF p[]={r.topLeft(),QPointF(r.x()+r.width(),r.y()),QPointF(r.x()+r.width(),r.y()+r.height()),QPointF(r.x(),r.y()+r.height())};polygon(p,4);}
    void drawRects(const QRectF* p,int n){if(p){ for(int i=0;i<n;++i){ drawRect(p[i]); } }}
    void drawRects(const QRect* p,int n){if(p){ for(int i=0;i<n;++i){ drawRect(QRectF(p[i])); } }}
    bool end() {
        if (!active_) {
            return false;
        }
        active_=false;
        if (failed_) {
            return false;
        }
        if (mode_==NpzMode::Density) {
            complete_=finish(floatData_,[](double a) {
                return float(npzClamp(0.0,a,1.0));
            });
        } else {
            complete_=finish(data_,[](double a) {
                return quantize(a);
            });
        }
        return complete_;
    }
    bool isComplete() const { return complete_; }
    NpzMode mode() const { return mode_; }
    int width() const { return w_; }
    int height() const { return h_; }
    const std::vector<uint8_t>& data() const { return data_; }
    const std::vector<float>& floatData() const { return floatData_; }
    void clear() {
        active_=false;
        failed_=false;
        complete_=false;
        w_=0;
        h_=0;
        std::vector<double>().swap(diff_);
        std::vector<QPointF>().swap(points_);
        std::vector<uint8_t>().swap(data_);
        std::vector<float>().swap(floatData_);
    }
};

// Streaming ZIP32 writer, one data.npy, C-order (channels,height,width).
class NpzWriter {
    static constexpr uint64_t Limit=0xffffffffULL;
    struct State {
        QSaveFile file; z_stream z; bool initialized=false;
        int c=0,h=0,w=0,count=0,threshold=255; NpzMode mode=NpzMode::Normal;
        uint64_t raw=0,compressed=0; uint32_t crc=crc32(0L,Z_NULL,0);
        unsigned char out[65536],row[65536];
        explicit State(const QString& p):file(p){std::memset(&z,0,sizeof(z));file.setDirectWriteFallback(false);}
        ~State(){if(initialized){ deflateEnd(&z); }if(file.isOpen()){ file.cancelWriting(); }}
    };
    std::unique_ptr<State> s_;
    static void le16(QByteArray& b,int i,uint16_t v){qToLittleEndian<uint16_t>(v,reinterpret_cast<uchar*>(b.data()+i));}
    static void le32(QByteArray& b,int i,uint32_t v){qToLittleEndian<uint32_t>(v,reinterpret_cast<uchar*>(b.data()+i));}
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
    int begin(const QString& path,int channels,int height,int width,NpzMode mode=NpzMode::AACompress,int threshold=255){
        cancel();if(path.isEmpty()||channels<=0||height<=0||width<=0||!npzValidOptions(mode,threshold)){ return -1; }
        static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559,"IEEE float32 required");
        try {const bool f=mode==NpzMode::Density;const QByteArray hdr=header(channels,height,width,f);
            const uint64_t plane=uint64_t(height)*width;
            if(plane>(Limit-1-uint64_t(hdr.size()))/uint64_t(channels)/(f?4:1)){ return -2; }
            s_.reset(new State(path));s_->c=channels;s_->h=height;s_->w=width;s_->mode=mode;s_->threshold=mode==NpzMode::DensityGrey?threshold:255;
            if(!s_->file.open(QIODevice::WriteOnly)){ return fail(-5); }
            const QByteArray blank(38,'\0');if(!writeAll(s_->file,blank.constData(),blank.size())){ return fail(-5); }
            if(deflateInit2(&s_->z,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK){ return fail(-4); }
            s_->initialized=true;int rc=feed(reinterpret_cast<const uchar*>(hdr.constData()),unsigned(hdr.size()));return rc?fail(rc):0;
        }catch(const std::bad_alloc&){return fail(-7);}
    }
    int append(const QImage& image){
        if(!ready()||npzIsDensity(s_->mode)||image.isNull()||image.format()!=QImage::Format_RGB32||image.width()!=s_->w||image.height()!=s_->h||image.paintingActive()){ return fail(-1); }
        const bool aa=s_->mode==NpzMode::AA;
        for(int y=0;y<s_->h;++y){const QRgb* src=reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for(int x=0;x<s_->w;){int n=std::min(65536,s_->w-x);
                if(aa){ for(int i=0;i<n;++i){ s_->row[i]=uint8_t(qRed(src[x+i])); } }
                else { for(int i=0;i<n;++i){ s_->row[i]=(src[x+i]&0x00ffffffU)?255:0; } }
                int rc=feed(s_->row,unsigned(n));if(rc){ return fail(rc); }x+=n;}}
        ++s_->count;return 0;
    }
    int append(const NpzDensity& density) {
        if (!ready() || !density.isComplete() ||
            density.mode()!=s_->mode ||
            density.width()!=s_->w || density.height()!=s_->h) {
            return fail(-1);
        }
        if (density.mode()==NpzMode::Density) {
            return appendFloat(density.floatData());
        }
        return appendBytes(density.data());
    }
private:
    int appendBytes(const std::vector<uint8_t>& data) {
        if (!ready() || s_->mode!=NpzMode::DensityGrey ||
            uint64_t(data.size())!=uint64_t(s_->w)*s_->h) {
            return fail(-1);
        }
        const int t=s_->threshold;
        for (std::size_t x=0;x<data.size();) {
            const std::size_t n=std::min(std::size_t(65536),data.size()-x);
            const unsigned char* src=data.data()+x;
            if (t<254) {
                for (std::size_t i=0;i<n;++i) {
                    s_->row[i]=npzThresholdValue(src[i],t);
                }
                src=s_->row;
            }
            const int rc=feed(src,static_cast<unsigned>(n));
            if (rc) {
                return fail(rc);
            }
            x+=n;
        }
        ++s_->count;
        return 0;
    }
    int appendFloat(const std::vector<float>& data) {
        if (!ready() || s_->mode!=NpzMode::Density ||
            uint64_t(data.size())!=uint64_t(s_->w)*s_->h) {
            return fail(-1);
        }
        for (std::size_t x=0;x<data.size();) {
            const std::size_t n=std::min(std::size_t(16384),data.size()-x);
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
            // NpzDensity::end already validates and clamps all values.
            const unsigned char* src=reinterpret_cast<const unsigned char*>(data.data()+x);
#else
            for (std::size_t i=0;i<n;++i) {
                uint32_t bits;
                std::memcpy(&bits,&data[x+i],4);
                qToLittleEndian<uint32_t>(bits,s_->row+4*i);
            }
            const unsigned char* src=s_->row;
#endif
            const int rc=feed(src,static_cast<unsigned>(n*4));
            if (rc) {
                return fail(rc);
            }
            x+=n;
        }
        ++s_->count;
        return 0;
    }
public:
    int end(){
        if(!s_||s_->count!=s_->c){ return fail(-1); }
        try {int rc=feed(Z_NULL,0,true);if(rc){ return fail(rc); }deflateEnd(&s_->z);s_->initialized=false;
            uint32_t offset=uint32_t(38+s_->compressed);QByteArray local(30,'\0'),central(46,'\0'),ending(22,'\0'),name("data.npy");
            le32(local,0,0x04034b50);le16(local,4,20);le16(local,8,8);le32(local,14,s_->crc);le32(local,18,uint32_t(s_->compressed));le32(local,22,uint32_t(s_->raw));le16(local,26,8);
            le32(central,0,0x02014b50);le16(central,4,20);le16(central,6,20);le16(central,10,8);le32(central,16,s_->crc);le32(central,20,uint32_t(s_->compressed));le32(central,24,uint32_t(s_->raw));le16(central,28,8);
            le32(ending,0,0x06054b50);le16(ending,8,1);le16(ending,10,1);le32(ending,12,54);le32(ending,16,offset);local+=name;central+=name;
            if(!writeAll(s_->file,central.constData(),central.size())||!writeAll(s_->file,ending.constData(),ending.size())||!s_->file.seek(0)||!writeAll(s_->file,local.constData(),local.size())){ return fail(-5); }
            bool ok=s_->file.commit();cancel();return ok?0:-5;
        }catch(const std::bad_alloc&){return fail(-7);}
    }
};
// Writer: 0 success; -1 invalid input/state; -2 ZIP32 overflow;
// -4 compression; -5 I/O; -7 allocation.
#endif
