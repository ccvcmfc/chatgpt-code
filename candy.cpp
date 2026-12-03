// Qt 5.9 / C++11. Standalone subpixel test dialog.
// Integration: connect(button, &QPushButton::clicked, this,
//     [this]() { showSubpixelTest(this); });
// Copy this file into your viewer project; declare showSubpixelTest(QWidget*).
#include <QtWidgets>
#include <QPainter>
#include <QPolygonF>
#include <algorithm>
#include <functional>
#include <cmath>
#include <QElapsedTimer>
#include <random>
#include <thread>
#include <vector>

namespace {
const int N = 16, D = 40;
struct Result {
    QImage off, aa, binary, exact, fast, fastMask;
    double fastArea=0, fastError=0, fastPixelError=0, fast8Area=0;
    qint64 refNs=0, fastNs=0;
    int fastGrayError=0, fastDiff=0, quantizedLost=0;
    int missingOff=0, missingAA=0, missingBinary=0;
    int extraAA=0, quantizedZero=0, lostAboveQuant=0, occupied=0;
    double binaryArea=0, exact8Area=0;
    QString missingDetails;
    double area=0, measured=0, pixelAbs=0;
    int maxGrayError=0;
};
// Convex polygon clipping against a pixel, in DBU coordinates.
QPolygonF clipEdge(const QPolygonF& in,int axis,double edge,bool lower) {
    QPolygonF out;
    if(in.isEmpty()) return out;
    auto coord=[&](const QPointF& p){return axis==0?p.x():p.y();};
    auto inside=[&](const QPointF& p){return lower?coord(p)>=edge:coord(p)<=edge;};
    QPointF a=in.last();
    for(const QPointF& b:in) {
        bool ia=inside(a),ib=inside(b);
        if(ia!=ib) {
            double t=(edge-coord(a))/(coord(b)-coord(a));
            out << a+(b-a)*t;
        }
        if(ib) out << b;
        a=b;
    }
    return out;
}
double pixelArea(QPolygonF p,int x,int y) {
    p=clipEdge(p,0,x*D,true);
    p=clipEdge(p,0,(x+1)*D,false);
    p=clipEdge(p,1,y*D,true);
    p=clipEdge(p,1,(y+1)*D,false);
    double a=0;
    for(int i=0;i<p.size();++i) {
        QPointF u=p[i]-QPointF(x*D,y*D);
        QPointF v=p[(i+1)%p.size()]-QPointF(x*D,y*D);
        a+=u.x()*v.y()-v.x()*u.y();
    }
    return qAbs(a)*0.5;
}
// Integrate the area to the right of each directed edge.
// For simple polygons, signed edge contributions reconstruct the filled area.
// Input polygons must have disjoint interiors; holes are not supported here.
void accumulateCoverage(QVector<double>& diff,int width,int height,const QPolygonF& p) {
    if(p.size()<3) return;
    auto add=[&](int y,int x,double a) {
        diff[y*(width+1)+x]+=a;
        diff[y*(width+1)+x+1]-=a;
    };
    {
        double orient=0;
        for(int i=0;i<p.size();++i) {
            QPointF a=p[i]-p[0],b=p[(i+1)%p.size()]-p[0];
            orient+=a.x()*b.y()-a.y()*b.x();
        }
        if(orient==0) return;
        for(int i=0;i<p.size();++i) {
            QPointF a=p[i],b=p[(i+1)%p.size()];
            if(a.y()==b.y()) continue;
            double sign=(a.y()>b.y()?1.0:-1.0)*(orient>0?1.0:-1.0);
            if(a.y()>b.y()) std::swap(a,b);
            int y0=qMax(0,int(std::floor(a.y()/D)));
            int y1=qMin(height,int(std::ceil(b.y()/D)));
            for(int y=y0;y<y1;++y) {
                double lo=qMax(a.y(),double(y*D)),hi=qMin(b.y(),double((y+1)*D));
                if(hi<=lo) continue;
                double u=a.x()+(b.x()-a.x())*(lo-a.y())/(b.y()-a.y());
                double v=a.x()+(b.x()-a.x())*(hi-a.y())/(b.y()-a.y());
                if(u>v) std::swap(u,v);
                int first=qBound(0,int(std::floor(u/D)),width);
                int full=qBound(0,int(std::ceil(v/D)),width);
                // Full-width contribution to all cells right of the edge.
                if(full<width) diff[y*(width+1)+full]+=sign*(hi-lo)*D;
                for(int x=first;x<full;++x) {
                    double L=x*D,R=(x+1)*D;
                    double area=0;
                    if(v==u) area=(hi-lo)*qBound(0.0,R-u,double(D));
                    else {
                        // Integral of clamp(R-X,0,D) over X in [u,v].
                        double l=qMin(v,L);
                        if(l>u) area+=(l-u)*D;
                        double m=qMax(u,L),n=qMin(v,R);
                        if(n>m) area+=(n-m)*(R-(m+n)*0.5);
                        area*= (hi-lo)/(v-u);
                    }
                    add(y,x,sign*area);
                }
            }
        }
    }
}
QVector<double> fastCoverage(const QVector<QPolygonF>& polys) {
    QVector<double> diff(N*(N+1),0.0),out(N*N,0.0);
    for(const QPolygonF& p:polys) accumulateCoverage(diff,N,N,p);
    for(int y=0;y<N;++y) {
        double a=0;
        for(int x=0;x<N;++x) {
            a+=diff[y*(N+1)+x];
            out[y*N+x]=a;
        }
    }
    return out;
}
int grayArea(double a) {
    // Stabilize exact half-integer ties against floating point noise.
    return qBound(0,int(std::floor(255.0*a/(D*D)+0.5+1e-10)),255);
}
Result render(int w,int h,int dx,int dy,int shape,bool reverse,int threshold) {
    const int x0=80+dx,y0=80+dy;
    Result r;
    QVector<QPolygonF> polys;
    auto rectPoly=[](int x,int y,int ww,int hh) {
        QPolygonF p;
        p << QPointF(x,y) << QPointF(x+ww,y)
          << QPointF(x+ww,y+hh) << QPointF(x,y+hh);
        return p;
    };
    if(shape==0) polys << rectPoly(x0,y0,w,h);
    else if(shape==1) {
        // 45-degree right triangle, legs 80 DBU.
        QPolygonF p;
        p << QPointF(x0,y0) << QPointF(x0+80,y0)
          << QPointF(x0,y0+80);
        polys << p;
    } else if(shape==2) {
        // Disjoint strips, each 10 DBU wide, separated by 10 DBU.
        polys << rectPoly(x0,y0,10,80) << rectPoly(x0+20,y0,10,80);
    } else if(shape==3) {
        // Touching halves: union is one 40 x 80 DBU rectangle.
        polys << rectPoly(x0,y0,20,80) << rectPoly(x0+20,y0,20,80);
    }
    else if(shape==4) polys << rectPoly(x0,y0,5,5);
    else if(shape==5) polys << rectPoly(x0,y0,1,1);
    else if(shape==6) {
        QPolygonF p;
        p << QPointF(x0,y0) << QPointF(x0+100,y0)
          << QPointF(x0+100,y0+100) << QPointF(x0+70,y0+100)
          << QPointF(x0+70,y0+20) << QPointF(x0+30,y0+20)
          << QPointF(x0+30,y0+100) << QPointF(x0,y0+100);
        polys << p;
    } else if(shape==7) {
        QPolygonF p;
        p << QPointF(x0,y0) << QPointF(x0+93,y0+17)
          << QPointF(x0+12,y0+71);
        polys << p;
    } else if(shape==8) polys << rectPoly(x0,y0,400,400);
    else if(shape==9) polys << rectPoly(300+dx,300+dy,80,80);
    else polys << rectPoly(x0,y0,40,80);
    if(reverse) std::reverse(polys.begin(),polys.end());
    QImage *images[]={&r.off,&r.aa,&r.binary,&r.exact,&r.fast,&r.fastMask};
    for(auto im:images) {
        *im=QImage(N,N,QImage::Format_RGB32);
        im->fill(Qt::black);
    }
    for(int mode=0;mode<2;++mode) {
        QPainter p(images[mode]);
        p.setRenderHint(QPainter::Antialiasing,mode!=0);
        p.setCompositionMode(mode ? QPainter::CompositionMode_Plus : QPainter::CompositionMode_SourceOver);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.scale(1.0/D,1.0/D);
        for(const QPolygonF& poly:polys) p.drawPolygon(poly);
    }
    QElapsedTimer timer;
    QVector<double> ref(N*N,0.0);
    timer.start();
    for(int y=0;y<N;++y) for(int x=0;x<N;++x)
        for(const QPolygonF& poly:polys) ref[y*N+x]+=pixelArea(poly,x,y);
    r.refNs=timer.nsecsElapsed();
    timer.restart();
    QVector<double> fast=fastCoverage(polys);
    r.fastNs=timer.nsecsElapsed();
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        double a=ref[y*N+x];
        double f=fast[y*N+x];
        if(qAbs(a)<1e-9) a=0;
        if(qAbs(f)<1e-9) f=0;
        int e=grayArea(a),g=grayArea(f);
        r.fastArea+=f/(D*D);
        r.fast8Area+=g/255.0;
        r.fastPixelError+=qAbs(f-a)/(D*D);
        r.fastGrayError=qMax(r.fastGrayError,qAbs(g-e));
        r.fastDiff+=(g!=e);
        r.quantizedLost+=(a>0 && e==0);
        r.fast.setPixel(x,y,qRgb(g,g,g));
        int m=g>=threshold?255:0;
        r.fastMask.setPixel(x,y,qRgb(m,m,m));
        int v=qRed(r.aa.pixel(x,y));
        int b=v>0?255:0;
        r.pixelAbs+=qAbs(v-e)/255.0;
        r.maxGrayError=qMax(r.maxGrayError,qAbs(v-e));
        r.exact.setPixel(x,y,qRgb(e,e,e));
        r.binary.setPixel(x,y,qRgb(b,b,b));
        r.area+=double(a)/(D*D);
        r.measured+=v/255.0;
        r.binaryArea+=b/255.0;
        r.exact8Area+=e/255.0;
        if(a>0) {
            ++r.occupied;
            if(v==0) {
                if(e==0) ++r.quantizedZero; else ++r.lostAboveQuant;
                r.missingDetails += QString("pixel (%1,%2): exact area=%3 DBU^2, expected gray=%4, actual=0\n").arg(x).arg(y).arg(a).arg(e);
            }
            r.missingOff+=qRed(r.off.pixel(x,y))==0;
            r.missingAA+=v==0;
            r.missingBinary+=b==0;
        } else r.extraAA+=v>0;
    }
    r.fastError=qAbs(r.fastArea-r.area);
    return r;
}
bool lost(const QImage &im) {
    for(int y=0;y<im.height();++y)
        for(int x=0;x<im.width();++x)
            if(qRed(im.pixel(x,y))>0) return false;
    return true;
}
// Synthetic non-overlapping polygons. Each occupies a separate grid slot.
QPolygonF benchmarkPolygon(int i,int side,int count,int kind,int size) {
    int cols=int(std::ceil(std::sqrt(double(count))));
    int rows=(count+cols-1)/cols;
    int sx=side*D/cols,sy=side*D/rows;
    int slot=qMin(sx,sy);
    unsigned hash=unsigned(i)*2654435761u;
    int k=size==3?int(hash%3):size;
    int span=k==0?5:(k==1?80:400);
    span=qMax(4,qMin(span,slot-2));
    int slack=qMax(1,slot-span);
    int x=(i%cols)*sx+int(hash%unsigned(slack));
    int y=(i/cols)*sy+int((hash>>12)%unsigned(slack));
    int t=kind==3?int((hash>>8)%3):kind;
    QPolygonF p;
    p<<QPointF(x,y);
    if(t==0) p<<QPointF(x+span,y)<<QPointF(x+span,y+span)<<QPointF(x,y+span);
    else if(t==1) p<<QPointF(x+span,y)<<QPointF(x+span,y+span/2)
                   <<QPointF(x+span/2,y+span/2)<<QPointF(x+span/2,y+span)<<QPointF(x,y+span);
    else p<<QPointF(x+span,y+span/4)<<QPointF(x+span/4,y+span);
    return p;
}
double polygonArea(const QPolygonF& p) {
    double a=0;
    for(int i=0;i<p.size();++i) {
        QPointF u=p[i]-p[0],v=p[(i+1)%p.size()]-p[0];
        a+=u.x()*v.y()-v.x()*u.y();
    }
    return qAbs(a)*0.5;
}
struct BenchResult {
    double init=0,acc=0,prefix=0,convert=0,total=0,aa=0,raw=0,expected=0,gray=0;
    qint64 invalid=0;
};
BenchResult benchmarkOnce(const QVector<QPolygonF>& polys,int side,int threads,bool compareAA) {
    BenchResult r;
    QElapsedTimer timer,total;
    total.start();timer.start();
    // Independent row bands: no shared writes. Polygons are dispatched by bbox.
    std::vector<QVector<int>> jobs(threads);
    std::vector<QVector<double>> buffers(threads);
    for(int t=0;t<threads;++t) {
        int h=(t+1)*side/threads-t*side/threads;
        buffers[t].resize(h*(side+1));
        buffers[t].fill(0.0);
    }
    for(int i=0;i<polys.size();++i) {
        QRectF b=polys[i].boundingRect();
        for(int t=0;t<threads;++t)
            if(b.bottom()>t*side/threads*D && b.top()<(t+1)*side/threads*D)
                jobs[t].append(i);
    }
    QVector<double> area(side*side,0.0);
    QByteArray gray(side*side,0);
    r.init=timer.nsecsElapsed()/1e6;timer.restart();
    const QPolygonF* input=polys.constData();
    auto accumulate=[&](int t) {
        int y0=t*side/threads,h=(t+1)*side/threads-y0;
        for(int i:jobs[t]) {
            if(y0==0) accumulateCoverage(buffers[t],side,h,input[i]);
            else {
                QPolygonF p=input[i].translated(0,-y0*D);
                accumulateCoverage(buffers[t],side,h,p);
            }
        }
    };
    auto parallel=[&](const std::function<void(int)>& fn) {
        std::vector<std::thread> workers;
        for(int t=1;t<threads;++t) workers.emplace_back(fn,t);
        fn(0);
        for(auto& w:workers) w.join();
    };
    parallel(accumulate);
    r.acc=timer.nsecsElapsed()/1e6;timer.restart();
    double* dest=area.data();
    parallel([&](int t) {
        int y0=t*side/threads,h=(t+1)*side/threads-y0;
        const double* src=buffers[t].constData();
        for(int y=0;y<h;++y) {
            double a=0;
            for(int x=0;x<side;++x) {
                a+=src[y*(side+1)+x];
                dest[(y+y0)*side+x]=a;
            }
        }
    });
    r.prefix=timer.nsecsElapsed()/1e6;timer.restart();
    char* bytes=gray.data();
    parallel([&](int t) {
        int lo=t*side/threads*side,hi=(t+1)*side/threads*side;
        for(int i=lo;i<hi;++i) bytes[i]=char(grayArea(dest[i]));
    });
    r.convert=timer.nsecsElapsed()/1e6;r.total=total.nsecsElapsed()/1e6;
    for(int i=0;i<area.size();++i) {
        r.raw+=dest[i]/(D*D);
        r.gray+=static_cast<unsigned char>(bytes[i])/255.0;
        r.invalid+=(dest[i]<-1e-7 || dest[i]>D*D+1e-7);
    }
    for(const auto& p:polys) r.expected+=polygonArea(p)/(D*D);
    if(compareAA) {
        timer.restart();
        QImage im(side,side,QImage::Format_RGB32);
        im.fill(Qt::black);
        QPainter p(&im);
        p.setRenderHint(QPainter::Antialiasing,true);
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        p.setPen(Qt::NoPen);p.setBrush(Qt::white);p.scale(1.0/D,1.0/D);
        for(const auto& poly:polys) p.drawPolygon(poly);
        p.end();
        r.aa=timer.nsecsElapsed()/1e6;
    }
    return r;
}
void showBenchmark(QWidget* parent) {
    QDialog dlg(parent);dlg.setWindowTitle("Coverage Performance Benchmark");
    QVBoxLayout* layout=new QVBoxLayout(&dlg);
    QFormLayout* form=new QFormLayout;layout->addLayout(form);
    QComboBox *side=new QComboBox,*count=new QComboBox,*kind=new QComboBox,*size=new QComboBox,*threads=new QComboBox;
    side->addItems(QStringList()<<"1000"<<"3000"<<"3500");side->setCurrentIndex(1);
    count->addItems(QStringList()<<"1000"<<"10000"<<"100000"<<"1000000");count->setCurrentIndex(1);
    kind->addItems(QStringList()<<"Rectangle"<<"Manhattan L"<<"Triangle"<<"Mixed");kind->setCurrentIndex(3);
    size->addItems(QStringList()<<"Tiny (5 DBU)"<<"Small (80 DBU)"<<"Large (400 DBU)"<<"Mixed");size->setCurrentIndex(3);
    threads->addItems(QStringList()<<"1"<<"2"<<"4");
    QSpinBox* repeat=new QSpinBox;repeat->setRange(1,10);repeat->setValue(5);
    QCheckBox* aa=new QCheckBox("Compare single-thread QPainter AA + Plus");aa->setChecked(true);
    form->addRow("Image side",side);form->addRow("Polygon count",count);
    form->addRow("Polygon type",kind);form->addRow("Requested size (clamped to slot)",size);
    form->addRow("Fast threads",threads);form->addRow("Repeats",repeat);form->addRow(aa);
    QPushButton* run=new QPushButton("Run benchmark");layout->addWidget(run);
    QPlainTextEdit* log=new QPlainTextEdit;log->setReadOnly(true);layout->addWidget(log);
    QObject::connect(run,&QPushButton::clicked,&dlg,[&](){
        run->setEnabled(false);
        int n=side->currentText().toInt(),c=count->currentText().toInt(),t=threads->currentText().toInt();
        int k=kind->currentIndex(),z=size->currentIndex(),rep=repeat->value();
        bool compare=aa->isChecked();
        log->appendPlainText(QString("\nImage %1 x %1 | Polygons %2 | Threads %3 | %4 | %5").arg(n).arg(c).arg(t).arg(kind->currentText()).arg(size->currentText()));
        log->repaint();
        QVector<QPolygonF> polys;polys.reserve(c);
        QElapsedTimer timer;timer.start();
        for(int i=0;i<c;++i) polys.append(benchmarkPolygon(i,n,c,k,z));
        log->appendPlainText(QString("Generation ms (excluded): %1").arg(timer.nsecsElapsed()/1e6));
        QVector<BenchResult> results;
        for(int i=0;i<rep;++i) {
            BenchResult r=benchmarkOnce(polys,n,t,compare);results.append(r);
            log->appendPlainText(QString("Run %1: init=%2 accumulate=%3 prefix=%4 uint8=%5 total=%6 AA=%7 ms | area error=%8 | invalid=%9")
                .arg(i+1).arg(r.init).arg(r.acc).arg(r.prefix).arg(r.convert).arg(r.total).arg(r.aa)
                .arg(qAbs(r.raw-r.expected),0,'g',12).arg(r.invalid));
            log->repaint();
        }
        auto median=[&](double BenchResult::*member) {
            QVector<double> v;for(const auto& r:results)v.append(r.*member);
            std::sort(v.begin(),v.end());int m=v.size()/2;
            return v.size()%2?v[m]:(v[m-1]+v[m])*0.5;
        };
        double ms=median(&BenchResult::total),ams=median(&BenchResult::aa);
        const BenchResult& last=results.last();
        log->appendPlainText(QString("MEDIAN ms: init=%1 accumulate=%2 prefix=%3 uint8=%4 total=%5 AA=%6\nPolygons/sec=%7 | AA/Fast=%8\nExpected area=%9 | Raw area=%10 | Gray area=%11 px^2\nCore buffers=%12 MiB (excludes polygons/jobs/Qt overhead)\n")
            .arg(median(&BenchResult::init)).arg(median(&BenchResult::acc)).arg(median(&BenchResult::prefix))
            .arg(median(&BenchResult::convert)).arg(ms).arg(ams).arg(ms>0?c*1000.0/ms:0)
            .arg(compare&&ms>0?ams/ms:0).arg(last.expected,0,'f',9).arg(last.raw,0,'f',9).arg(last.gray,0,'f',9)
            .arg((8.0*n*(n+1)+9.0*n*n)/(1024*1024)));
        run->setEnabled(true);
    });
    dlg.resize(850,600);dlg.exec();
}
class PhaseMap : public QWidget {
    QImage im;
public:
    std::function<void(int,int)> selected;
    PhaseMap(QWidget *p=nullptr):QWidget(p) {setMinimumSize(200,200);setMouseTracking(true);}
    void setMap(const QImage &v){im=v;update();}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.fillRect(rect(),Qt::black);
        int k=qMin(width(),height())/D;
        if(!im.isNull() && k>0)p.drawImage(QRect(0,0,k*D,k*D),im);
    }
    void mousePressEvent(QMouseEvent *e) override {
        int k=qMin(width(),height())/D;
        if(k<=0 || im.isNull())return;
        int x=e->pos().x()/k,y=e->pos().y()/k;
        if(x>=0 && x<D && y>=0 && y<D && selected)selected(x,y);
    }
};
class PixelView : public QWidget {
    QImage im;
public:
    PixelView(QWidget *p=nullptr):QWidget(p) {
        setMinimumSize(140,140);
        setMouseTracking(true);
    }
    void setImage(const QImage &v) {im=v;update();}
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(),Qt::black);
        if(im.isNull()) return;
        const int s=qMin(width(),height())/N;
        if(s<=0)return;
        p.drawImage(QRect(0,0,s*N,s*N),im);
        p.setPen(QColor(90,90,90));
        for(int i=0;i<=N;++i) {
            p.drawLine(i*s,0,i*s,N*s);
            p.drawLine(0,i*s,N*s,i*s);
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        int s=qMin(width(),height())/N;
        if(s<=0||im.isNull())return;
        int x=e->pos().x()/s,y=e->pos().y()/s;
        if(im.rect().contains(x,y))
            QToolTip::showText(e->globalPos(),
                QString("Pixel (%1,%2) Gray=%3").arg(x).arg(y).arg(qRed(im.pixel(x,y))),this);
    }
};
}
void showSubpixelTest(QWidget *parent) {
    QDialog dlg(parent);
    dlg.setWindowTitle("Subpixel Test - 0.05 nm DBU / 2 nm pixel");
    QVBoxLayout *layout=new QVBoxLayout(&dlg);
    QFormLayout *form=new QFormLayout;
    layout->addLayout(form);
    QSpinBox *w=new QSpinBox, *h=new QSpinBox,
             *dx=new QSpinBox,*dy=new QSpinBox;
    w->setRange(1,400);h->setRange(1,400);
    w->setValue(5);h->setValue(400);
    dx->setRange(0,39);dy->setRange(0,39);
    QComboBox *shape=new QComboBox;
    shape->addItem("Rectangle (custom; default 0.25 nm thin)");
    shape->addItem("45 degree triangle (80 DBU legs)");
    shape->addItem("Two disjoint strips (10 DBU gap)");
    shape->addItem("Two touching halves (20 DBU each)");
    shape->addItem("Tiny square 5 x 5 DBU");
    shape->addItem("Tiny square 1 x 1 DBU");
    shape->addItem("Concave U polygon");
    shape->addItem("Arbitrary triangle");
    shape->addItem("Large rectangle 400 x 400 DBU");
    shape->addItem("Crosses internal tile seam x/y=320 DBU");
    shape->addItem("Single rectangle 40 x 80 DBU");
    QSpinBox *threshold=new QSpinBox;
    threshold->setRange(1,255);threshold->setValue(128);
    form->addRow("Coverage mask threshold",threshold);
    QCheckBox *reverse=new QCheckBox("Reverse polygon draw order");
    form->addRow("Shape",shape);
    form->addRow(reverse);
    form->addRow("Width (DBU; rectangle only)",w);form->addRow("Height (DBU)",h);
    form->addRow("X phase (DBU)",dx);form->addRow("Y phase (DBU)",dy);
    QHBoxLayout *panels=new QHBoxLayout;
    layout->addLayout(panels);
    PixelView *views[6];
    const char *names[]={"AA OFF (NoPen)","Coverage (AA + Plus)","AA > 0","Reference coverage","Fast coverage","Fast threshold mask"};
    for(int i=0;i<6;++i) {
        QVBoxLayout *col=new QVBoxLayout;
        panels->addLayout(col);
        col->addWidget(new QLabel(names[i]));
        views[i]=new PixelView;
        col->addWidget(views[i]);
    }
    QLabel *status=new QLabel;
    status->setWordWrap(true);
    layout->addWidget(status);
    QPushButton *run=new QPushButton("Run single"),
                *sweep=new QPushButton("Sweep 1600 phases");
    QHBoxLayout *buttons=new QHBoxLayout;
    layout->addLayout(buttons);
    buttons->addWidget(run);buttons->addWidget(sweep);
    QPushButton* bench=new QPushButton("Performance Benchmark");
    buttons->addWidget(bench);
    QObject::connect(bench,&QPushButton::clicked,&dlg,[&](){showBenchmark(&dlg);});
    QPlainTextEdit *log=new QPlainTextEdit;
    log->setReadOnly(true);
    QHBoxLayout *bottom=new QHBoxLayout;
    layout->addLayout(bottom);
    QVBoxLayout *mapCol=new QVBoxLayout;
    bottom->addLayout(mapCol);
    mapCol->addWidget(new QLabel("Area error heatmap (black=0, red=max; X right, Y down)"));
    PhaseMap *map=new PhaseMap;
    mapCol->addWidget(map);
    bottom->addWidget(log,1);
    QPlainTextEdit *detail=new QPlainTextEdit;
    detail->setReadOnly(true);
    detail->setMaximumHeight(170);
    layout->addWidget(detail);
    QVector<double> errors(D*D);
    int sweepW=0,sweepH=0,sweepShape=0;
    bool sweepReverse=false;
    auto single=[&]() {
        Result r=render(w->value(),h->value(),dx->value(),dy->value(),shape->currentIndex(),reverse->isChecked(),threshold->value());
        views[0]->setImage(r.off);views[1]->setImage(r.aa);
        views[2]->setImage(r.binary);views[3]->setImage(r.exact);
        views[4]->setImage(r.fast);views[5]->setImage(r.fastMask);
        status->setText(QString("Missing occupied pixels OFF/ON/Binary: %1/%2/%3 | Area exact/AA: %4/%5 px^2")
          .arg(r.missingOff).arg(r.missingAA).arg(r.missingBinary).arg(r.area).arg(r.measured));
        detail->setPlainText(QString("Phase (%1,%2) DBU | exact=%3 | exact rounded 8bit=%4 | AA=%5 | binary=%6 px^2\nSigned Coverage error=%7 px^2 (%8%) | missing: expected gray=0: %9, expected gray>0: %10\n")
            .arg(dx->value()).arg(dy->value()).arg(r.area,0,'f',8).arg(r.exact8Area,0,'f',8).arg(r.measured,0,'f',8).arg(r.binaryArea,0,'f',8)
            .arg(r.measured-r.area,0,'f',8).arg(100*(r.measured-r.area)/r.area,0,'f',4)
            .arg(r.quantizedZero).arg(r.lostAboveQuant)+QString("Pixel L1 error vs exact8: %1 px^2 | Max gray error: %2\n").arg(r.pixelAbs,0,'f',8).arg(r.maxGrayError)+QString("Fast raw area=%1 | Fast rounded area=%2 | Raw area error=%3 | Raw pixel L1=%4 px^2 | Gray diff=%5 | Max gray=%6 | Quantized zero=%7 | Ref/Fast us=%8/%9\n")
            .arg(r.fastArea,0,'f',12).arg(r.fast8Area,0,'f',8).arg(r.fastError,0,'g',12).arg(r.fastPixelError,0,'g',12)
            .arg(r.fastDiff).arg(r.fastGrayError).arg(r.quantizedLost).arg(r.refNs/1000.0).arg(r.fastNs/1000.0)+r.missingDetails);
    };
    map->selected=[&](int x,int y) {
        w->setValue(sweepW);h->setValue(sweepH);
        shape->setCurrentIndex(sweepShape);reverse->setChecked(sweepReverse);
        dx->setValue(x);dy->setValue(y);single();
    };
    QObject::connect(run,&QPushButton::clicked,&dlg,single);
    QObject::connect(sweep,&QPushButton::clicked,&dlg,[&]() {
        int lo=0,la=0,lb=0,po=0,pa=0,pb=0,extra=0;
        double maxAreaError=-1, minAA=1e100,maxAA=0,sumAbs=0;
        int wx=0,wy=0,qz=0,lq=0,occupied=0;
        Result worst;
        sweepW=w->value();sweepH=h->value();
        sweepShape=shape->currentIndex();sweepReverse=reverse->isChecked();
        double maxPixelAbs=0; int maxGray=0;
        double fastMax=0,fastL1=0,fastMin=1e100,fastMaxArea=0;
        qint64 refNs=0,fastNs=0,fastDiff=0,quantLost=0;
        int fastGray=0,fastLost=0,fx=0,fy=0;
        log->clear();
        for(int y=0;y<D;++y) for(int x=0;x<D;++x) {
            Result r=render(w->value(),h->value(),x,y,sweepShape,sweepReverse,threshold->value());
            fastMax=qMax(fastMax,r.fastError);
            if(r.fastPixelError>fastL1){fastL1=r.fastPixelError;fx=x;fy=y;}
            fastMin=qMin(fastMin,r.fastArea);fastMaxArea=qMax(fastMaxArea,r.fastArea);
            refNs+=r.refNs;fastNs+=r.fastNs;fastDiff+=r.fastDiff;
            quantLost+=r.quantizedLost;fastGray=qMax(fastGray,r.fastGrayError);
            fastLost+=lost(r.fast);
            lo+=lost(r.off);la+=lost(r.aa);lb+=lost(r.binary);
            po+=r.missingOff;pa+=r.missingAA;pb+=r.missingBinary;
            extra+=r.extraAA;
            maxPixelAbs=qMax(maxPixelAbs,r.pixelAbs);maxGray=qMax(maxGray,r.maxGrayError);
            double err=qAbs(r.area-r.measured);
            errors[y*D+x]=err;
            sumAbs+=err;
            minAA=qMin(minAA,r.measured);maxAA=qMax(maxAA,r.measured);
            qz+=r.quantizedZero;lq+=r.lostAboveQuant;occupied+=r.occupied;
            if(err>maxAreaError){maxAreaError=err;wx=x;wy=y;worst=r;}
            if(lost(r.aa)) log->appendPlainText(QString("AA lost: %1,%2").arg(x).arg(y));
        }
        log->appendPlainText(QString("1600 phases\nWhole shape lost OFF/ON/Binary: %1/%2/%3\nMissing occupied pixels (total) OFF/ON/Binary: %4/%5/%6\nCoverage extra pixels: %7\nMax Coverage area error: %8 px^2")
            .arg(lo).arg(la).arg(lb).arg(po).arg(pa).arg(pb).arg(extra).arg(maxAreaError));
        log->appendPlainText(QString("Qt runtime: %1\nRectangle input: %2 x %3 DBU\nTotal occupied pixel instances: %4\nAA missing with expected gray=0: %5\nAA missing with expected gray>0: %6\nWorst phase X/Y: %7/%8 DBU\nExact area: %9 px^2\nExact rounded 8bit area: %10 px^2\nWorst Coverage area: %11 px^2\nSigned relative error: %12%\nMin/max AA area: %13/%14 px^2\nMean absolute area error: %15 px^2")
            .arg(qVersion()).arg(sweepW).arg(sweepH).arg(occupied).arg(qz).arg(lq).arg(wx).arg(wy)
            .arg(worst.area,0,'f',8).arg(worst.exact8Area,0,'f',8).arg(worst.measured,0,'f',8)
            .arg(100*(worst.measured-worst.area)/worst.area,0,'f',4)
            .arg(minAA,0,'f',8).arg(maxAA,0,'f',8).arg(sumAbs/(D*D),0,'f',8));
        log->appendPlainText(QString("Case: %1 | Reverse: %2\nMax pixel L1 error vs exact8: %3 px^2\nMax individual gray error: %4")
            .arg(shape->currentText()).arg(sweepReverse).arg(maxPixelAbs,0,'f',8).arg(maxGray));
        log->appendPlainText(QString("\nFAST COVERAGE vs REFERENCE (1600 phases)\nRaw min/max area: %1 / %2 px^2\nMax raw total area error: %3 px^2\nMax raw pixel L1 error: %4 px^2 (phase %5/%6)\nGray diff pixel instances: %7\nMax gray error: %8\nReference occupied but quantized zero: %9\nFast whole shape lost after quantization: %10\nReference total ms: %11\nFast total ms: %12\nReference/Fast ratio: %13")
            .arg(fastMin,0,'f',12).arg(fastMaxArea,0,'f',12).arg(fastMax,0,'g',12).arg(fastL1,0,'g',12)
            .arg(fx).arg(fy).arg(fastDiff).arg(fastGray).arg(quantLost).arg(fastLost)
            .arg(refNs/1e6,0,'f',3).arg(fastNs/1e6,0,'f',3).arg(fastNs?double(refNs)/fastNs:0,0,'f',2));
        QImage heat(D,D,QImage::Format_RGB32);
        for(int y=0;y<D;++y)for(int x=0;x<D;++x) {
            int red=maxAreaError>0?qRound(255*errors[y*D+x]/maxAreaError):0;
            heat.setPixel(x,y,qRgb(red,0,0));
        }
        map->setMap(heat);
        dx->setValue(wx);dy->setValue(wy);single();
    });
    single();
    dlg.resize(1200,900);
    dlg.exec();
}
