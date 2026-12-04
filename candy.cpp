#ifndef NPZ_COVERAGE_H
#define NPZ_COVERAGE_H

#include <QImage>
#include <QPainter>
#include <QTransform>
#include <QPolygonF>
#include <QRectF>
#include <QVector>
#include <QtGlobal>
#include <cmath>
#include <algorithm>
#include <limits>

// Qt 5.9 / C++11. Single-thread, non-overlapping simple polygon interiors.
// Input points are in painter logical coordinates. Supply an offset-free affine
// world transform mapping directly to image pixel coordinates (including Y flip).
// Assumes identity window/viewport and device pixel ratio 1.
class NpzCoverage {
public:
    bool begin(int width,int height,const QTransform& transform) {
        m_active=false;
        m_failed=false;
        if(width<=0 || height<=0 || width==std::numeric_limits<int>::max()
           || qint64(width+1)*height>std::numeric_limits<int>::max()/int(sizeof(double))
           || !validTransform(transform)) return false;
        m_transform=transform; m_width=width; m_height=height;
        m_diff.resize((width+1)*height);
        m_diff.fill(0.0);
        m_active=true;
        return true;
    }
    bool begin(int width,int height,const QPainter* painter) {
        if(!painter || !painter->isActive()) {m_active=false;return false;}
        return begin(width,height,painter->worldTransform());
    }
    bool setTransform(const QTransform& transform) {
        if(!m_active || !validTransform(transform)) {m_failed=true;return false;}
        m_transform=transform;
        return true;
    }
    void drawPolygon(const QPolygonF& p) { drawPolygon(p.constData(),p.size()); }
    void drawPolygon(const QPointF* p,int count) {
        if(!m_active || m_failed || !p || count<3) return;
        m_points.resize(count);
        for(int i=0;i<count;++i) {
            if(!mapPoint(p[i],m_points[i])) {m_failed=true;return;}
        }
        accumulateCoverage(m_points.constData(),count);
    }
    void drawPolygon(const QPoint* p,int count) {
        if(!m_active || m_failed || !p || count<3) return;
        m_points.resize(count);
        for(int i=0;i<count;++i) {
            if(!mapPoint(QPointF(p[i]),m_points[i])) {m_failed=true;return;}
        }
        accumulateCoverage(m_points.constData(),count);
    }
    void drawRects(const QRectF* rects,int count) {
        if(!rects) return;
        for(int i=0;i<count;++i) drawRect(rects[i]);
    }
    void drawRects(const QRect* rects,int count) {
        if(!rects) return;
        for(int i=0;i<count;++i) drawRect(QRectF(rects[i]));
    }
    void drawRect(const QRectF& r) {
        if(!m_active || m_failed || r.width()<=0 || r.height()<=0) return;
        const QPointF p[4]={QPointF(r.x(),r.y()),QPointF(r.x()+r.width(),r.y()),
            QPointF(r.x()+r.width(),r.y()+r.height()),QPointF(r.x(),r.y()+r.height())};
        drawPolygon(p,4);
    }
    // Caller must end any QPainter painting on image before calling end().
    // Writes every pixel of the existing image; no new image is allocated.
    bool end(QImage& image) {
        if(!m_active) return false;
        m_active=false;
        if(m_failed || image.isNull() || image.paintingActive() ||
           image.width()!=m_width || image.height()!=m_height) return false;
        const QImage::Format format=image.format();
        if(format!=QImage::Format_RGB32 && format!=QImage::Format_Grayscale8)
            return false;
        const double* src=m_diff.constData();
        for(int y=0;y<m_height;++y) {
            const double* row=src+y*(m_width+1);
            uchar* dst=image.scanLine(y);
            double a=0;
            for(int x=0;x<m_width;++x) {
                a+=row[x];
                if(!std::isfinite(a)) return false;
                const int g=a<=0?0:a>=1?255:qMin(255,int(a*255.0+0.5+1e-10));
                if(format==QImage::Format_RGB32) reinterpret_cast<QRgb*>(dst)[x]=qRgb(g,g,g);
                else dst[x]=uchar(g);
            }
            if(format==QImage::Format_Grayscale8)
                for(int x=m_width;x<image.bytesPerLine();++x) dst[x]=0;
        }
        return true;
    }
    void clear() {
        m_active=false; m_failed=false;
        QVector<double>().swap(m_diff);
        QVector<QPointF>().swap(m_points);
    }
private:
    static bool validTransform(const QTransform& t) {
        return t.isAffine() && t.isInvertible() &&
            std::isfinite(t.m11()) && std::isfinite(t.m12()) &&
            std::isfinite(t.m21()) && std::isfinite(t.m22()) &&
            std::isfinite(t.dx()) && std::isfinite(t.dy());
    }
    bool mapPoint(const QPointF& p,QPointF& out) const {
        out=m_transform.map(p);
        return std::isfinite(out.x()) && std::isfinite(out.y()) &&
               std::abs(out.x())<=1e12 && std::abs(out.y())<=1e12;
    }
    QTransform m_transform;
    int m_width=0,m_height=0;
    bool m_active=false,m_failed=false;
    QVector<double> m_diff;
    QVector<QPointF> m_points;

void accumulateCoverage(const QPointF* pts,int count) {
    const int width=m_width,height=m_height;
    const double D=1.0;
    QVector<double>& diff=m_diff;
    if(count<3) return;
    double orient=0;
    const QPointF origin=pts[0];
    for(int i=0;i<count;++i) {
        const QPointF a=pts[i]-origin,b=pts[i+1==count?0:i+1]-origin;
        orient+=a.x()*b.y()-a.y()*b.x();
    }
    if(orient==0) return;
    const double winding=orient>0?1.0:-1.0;
    const int stride=width+1;
    double* base=diff.data();
    for(int i=0;i<count;++i) {
        QPointF a=pts[i],b=pts[i+1==count?0:i+1];
        if(a.y()==b.y()) continue;
        const double sign=(a.y()>b.y()?1.0:-1.0)*winding;
        if(a.y()>b.y()) std::swap(a,b);
        const int y0=qMax(0,int(std::floor(qBound(0.0,a.y()/D,double(height)))));
        const int y1=qMin(height,int(std::ceil(qBound(0.0,b.y()/D,double(height)))));
        if(y0>=y1) continue;
        if(a.x()==b.x()) {
            const double xx=a.x();
            if(xx>=double(width)*D) continue;
            const int col=xx<=0?0:int(std::floor(xx/D));
            const double partial=xx<=0?double(D):(col+1)*D-xx;
            // Difference of [partial, full, full, ...].
            const double left=sign*partial,right=sign*(D-partial);
            for(int y=y0;y<y1;++y) {
                double* row=base+y*stride+col;
                const double h=qMin(b.y(),double((y+1)*D))-qMax(a.y(),double(y*D));
                row[0]+=h*left;
                if(col+1<width) row[1]+=h*right;
            }
            continue;
        }
        const double slope=(b.x()-a.x())/(b.y()-a.y());
        for(int y=y0;y<y1;++y) {
            const double lo=qMax(a.y(),double(y*D)),hi=qMin(b.y(),double((y+1)*D));
            if(hi<=lo) continue;
            double u=lo==a.y()?a.x():a.x()+slope*(lo-a.y());
            double v=hi==b.y()?b.x():a.x()+slope*(hi-a.y());
            if(u>v) std::swap(u,v);
            const int first=qBound(0,int(std::floor(qBound(0.0,u/D,double(width)))),width);
            const int full=qBound(0,int(std::ceil(qBound(0.0,v/D,double(width)))),width);
            double* row=base+y*stride;
            const double signedH=sign*(hi-lo);
            if(full<width) row[full]+=signedH*D;
            const double factor=v==u?0.0:signedH/(v-u);
            for(int x=first;x<full;++x) {
                const double L=x*D,R=(x+1)*D;
                double area=0;
                if(v==u) area=signedH*qBound(0.0,R-u,double(D));
                else {
                    const double l=qMin(v,L);
                    if(l>u) area+=(l-u)*D;
                    const double m=qMax(u,L),n=qMin(v,R);
                    if(n>m) area+=(n-m)*(R-(m+n)*0.5);
                    area*=factor;
                }
                row[x]+=area;
                row[x+1]-=area;
            }
        }
    }
}

};

#endif // NPZ_COVERAGE_H
