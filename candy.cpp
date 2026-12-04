#ifndef NPZ_COVERAGE_H
#define NPZ_COVERAGE_H

#include <QImage>
#include <QPolygonF>
#include <QRectF>
#include <QVector>
#include <QtGlobal>
#include <cmath>
#include <algorithm>
#include <limits>

// Qt 5.9 / C++11. Single-thread, non-overlapping simple polygon interiors.
// Region and input points must use the same CAD units.
// No pen, AA, or artificial pixel offset. yUp=true for CAD Y increasing upward.
class NpzCoverage {
public:
    bool begin(const QRectF& region,int width,int height,bool yUp=true) {
        m_active=false;
        m_failed=false;
        if(width<=0 || height<=0 || width==std::numeric_limits<int>::max()
           || !std::isfinite(region.x()) || !std::isfinite(region.y())
           || !std::isfinite(region.width()) || !std::isfinite(region.height())
           || region.width()<=0 || region.height()<=0
           || qint64(width+1)*height>std::numeric_limits<int>::max()/int(sizeof(double)))
            return false;
        m_sx=width/region.width(); m_sy=height/region.height();
        if(!std::isfinite(m_sx)||!std::isfinite(m_sy)) return false;
        m_region=region; m_width=width; m_height=height; m_yUp=yUp;
        m_diff.resize((width+1)*height);
        m_diff.fill(0.0);
        m_active=true;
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
    QImage end() {
        if(!m_active) return QImage();
        m_active=false;
        if(m_failed) return QImage();
        QImage image(m_width,m_height,QImage::Format_Grayscale8);
        if(image.isNull()) return image;
        const double* src=m_diff.constData();
        for(int y=0;y<m_height;++y) {
            const double* row=src+y*(m_width+1);
            uchar* dst=image.scanLine(m_yUp?m_height-1-y:y);
            double a=0;
            for(int x=0;x<m_width;++x) {
                a+=row[x];
                if(!std::isfinite(a)) return QImage();
                dst[x]=a<=0?0:a>=1?255:uchar(qMin(255,int(a*255.0+0.5+1e-10)));
            }
            for(int x=m_width;x<image.bytesPerLine();++x) dst[x]=0;
        }
        return image;
    }
    void clear() {
        m_active=false; m_failed=false;
        QVector<double>().swap(m_diff);
        QVector<QPointF>().swap(m_points);
    }
private:
    bool mapPoint(const QPointF& p,QPointF& out) const {
        const double x=(p.x()-m_region.x())*m_sx;
        const double y=(p.y()-m_region.y())*m_sy;
        // Reject non-finite or extreme normalized coordinates before edge arithmetic.
        if(!std::isfinite(x)||!std::isfinite(y)||std::abs(x)>1e12||std::abs(y)>1e12) return false;
        out=QPointF(x,y); return true;
    }
    QRectF m_region;
    int m_width=0,m_height=0;
    double m_sx=0,m_sy=0;
    bool m_active=false,m_failed=false,m_yUp=true;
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
            double* row=base+y0*stride+col;
            for(int y=y0;y<y1;++y,row+=stride) {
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
