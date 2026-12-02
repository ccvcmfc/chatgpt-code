// Qt 5.9 / C++11. Standalone subpixel test dialog.
// Integration: connect(button, &QPushButton::clicked, this,
//     [this]() { showSubpixelTest(this); });
// Copy this file into your viewer project; declare showSubpixelTest(QWidget*).
#include <QtWidgets>
#include <QPainter>
#include <QPolygonF>
#include <algorithm>
#include <functional>

namespace {
const int N = 16, D = 40;
struct Result {
    QImage off, aa, binary, exact;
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
Result render(int w,int h,int dx,int dy,int shape,bool reverse) {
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
    } else {
        // Touching halves: union is one 40 x 80 DBU rectangle.
        polys << rectPoly(x0,y0,20,80) << rectPoly(x0+20,y0,20,80);
    }
    if(reverse) std::reverse(polys.begin(),polys.end());
    QImage *images[]={&r.off,&r.aa,&r.binary,&r.exact};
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
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        double a=0;
        for(const QPolygonF& poly:polys) a+=pixelArea(poly,x,y);
        a=qBound(0.0,a,double(D*D));
        int e=qRound(255.0*a/(D*D));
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
    return r;
}
bool lost(const QImage &im) {
    for(int y=0;y<im.height();++y)
        for(int x=0;x<im.width();++x)
            if(qRed(im.pixel(x,y))>0) return false;
    return true;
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
        setMinimumSize(180,180);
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
    QCheckBox *reverse=new QCheckBox("Reverse polygon draw order");
    form->addRow("Shape",shape);
    form->addRow(reverse);
    form->addRow("Width (DBU; rectangle only)",w);form->addRow("Height (DBU)",h);
    form->addRow("X phase (DBU)",dx);form->addRow("Y phase (DBU)",dy);
    QHBoxLayout *panels=new QHBoxLayout;
    layout->addLayout(panels);
    PixelView *views[4];
    const char *names[]={"AA OFF (NoPen)","Coverage (AA + Plus)","Coverage > 0","Exact coverage"};
    for(int i=0;i<4;++i) {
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
    detail->setMaximumHeight(110);
    layout->addWidget(detail);
    QVector<double> errors(D*D);
    int sweepW=0,sweepH=0,sweepShape=0;
    bool sweepReverse=false;
    auto single=[&]() {
        Result r=render(w->value(),h->value(),dx->value(),dy->value(),shape->currentIndex(),reverse->isChecked());
        views[0]->setImage(r.off);views[1]->setImage(r.aa);
        views[2]->setImage(r.binary);views[3]->setImage(r.exact);
        status->setText(QString("Missing occupied pixels OFF/ON/Binary: %1/%2/%3 | Area exact/AA: %4/%5 px^2")
          .arg(r.missingOff).arg(r.missingAA).arg(r.missingBinary).arg(r.area).arg(r.measured));
        detail->setPlainText(QString("Phase (%1,%2) DBU | exact=%3 | exact rounded 8bit=%4 | AA=%5 | binary=%6 px^2\nSigned Coverage error=%7 px^2 (%8%) | missing: expected gray=0: %9, expected gray>0: %10\n")
            .arg(dx->value()).arg(dy->value()).arg(r.area,0,'f',8).arg(r.exact8Area,0,'f',8).arg(r.measured,0,'f',8).arg(r.binaryArea,0,'f',8)
            .arg(r.measured-r.area,0,'f',8).arg(100*(r.measured-r.area)/r.area,0,'f',4)
            .arg(r.quantizedZero).arg(r.lostAboveQuant)+QString("Pixel L1 error vs exact8: %1 px^2 | Max gray error: %2\n").arg(r.pixelAbs,0,'f',8).arg(r.maxGrayError)+r.missingDetails);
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
        log->clear();
        for(int y=0;y<D;++y) for(int x=0;x<D;++x) {
            Result r=render(w->value(),h->value(),x,y,sweepShape,sweepReverse);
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
        QImage heat(D,D,QImage::Format_RGB32);
        for(int y=0;y<D;++y)for(int x=0;x<D;++x) {
            int red=maxAreaError>0?qRound(255*errors[y*D+x]/maxAreaError):0;
            heat.setPixel(x,y,qRgb(red,0,0));
        }
        map->setMap(heat);
        dx->setValue(wx);dy->setValue(wy);single();
    });
    single();
    dlg.resize(1000,850);
    dlg.exec();
}
