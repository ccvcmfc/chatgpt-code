// Qt 5.9 / C++11. Standalone subpixel test dialog.
// Integration: connect(button, &QPushButton::clicked, this,
//     [this]() { showSubpixelTest(this); });
// Copy this file into your viewer project; declare showSubpixelTest(QWidget*).
#include <QtWidgets>
#include <QPainter>
#include <QPolygonF>
#include <algorithm>

namespace {
const int N = 16, D = 40;
struct Result {
    QImage off, aa, binary, exact;
    int missingOff=0, missingAA=0, missingBinary=0;
    int extraAA=0;
    double area=0, measured=0;
};
Result render(int w,int h,int dx,int dy) {
    const int x0=80+dx,y0=80+dy;
    Result r;
    QImage *images[]={&r.off,&r.aa,&r.binary,&r.exact};
    for(auto im:images) {
        *im=QImage(N,N,QImage::Format_RGB32);
        im->fill(Qt::black);
    }
    for(int mode=0;mode<2;++mode) {
        QPainter p(images[mode]);
        p.setRenderHint(QPainter::Antialiasing,mode!=0);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.scale(1.0/D,1.0/D);
        QPolygonF poly;
        poly << QPointF(x0,y0) << QPointF(x0+w,y0)
             << QPointF(x0+w,y0+h) << QPointF(x0,y0+h);
        p.drawPolygon(poly);
    }
    for(int y=0;y<N;++y) for(int x=0;x<N;++x) {
        int ox=std::max(0,std::min(x0+w,(x+1)*D)-std::max(x0,x*D));
        int oy=std::max(0,std::min(y0+h,(y+1)*D)-std::max(y0,y*D));
        int a=ox*oy;
        int e=qRound(255.0*a/(D*D));
        int v=qRed(r.aa.pixel(x,y));
        int b=v>0?255:0;
        r.exact.setPixel(x,y,qRgb(e,e,e));
        r.binary.setPixel(x,y,qRgb(b,b,b));
        r.area+=double(a)/(D*D);
        r.measured+=v/255.0;
        if(a>0) {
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
    form->addRow("Width (DBU)",w);form->addRow("Height (DBU)",h);
    form->addRow("X phase (DBU)",dx);form->addRow("Y phase (DBU)",dy);
    QHBoxLayout *panels=new QHBoxLayout;
    layout->addLayout(panels);
    PixelView *views[4];
    const char *names[]={"AA OFF","AA ON","AA > 0","Exact coverage"};
    for(int i=0;i<4;++i) {
        QVBoxLayout *col=new QVBoxLayout;
        panels->addLayout(col);
        col->addWidget(new QLabel(names[i]));
        views[i]=new PixelView;
        col->addWidget(views[i]);
    }
    QLabel *status=new QLabel;
    layout->addWidget(status);
    QPushButton *run=new QPushButton("Run single"),
                *sweep=new QPushButton("Sweep 1600 phases");
    QHBoxLayout *buttons=new QHBoxLayout;
    layout->addLayout(buttons);
    buttons->addWidget(run);buttons->addWidget(sweep);
    QPlainTextEdit *log=new QPlainTextEdit;
    log->setReadOnly(true);layout->addWidget(log);
    auto single=[&]() {
        Result r=render(w->value(),h->value(),dx->value(),dy->value());
        views[0]->setImage(r.off);views[1]->setImage(r.aa);
        views[2]->setImage(r.binary);views[3]->setImage(r.exact);
        status->setText(QString("Missing occupied pixels OFF/ON/Binary: %1/%2/%3 | Area exact/AA: %4/%5 px^2")
          .arg(r.missingOff).arg(r.missingAA).arg(r.missingBinary).arg(r.area).arg(r.measured));
    };
    QObject::connect(run,&QPushButton::clicked,&dlg,single);
    QObject::connect(sweep,&QPushButton::clicked,&dlg,[&]() {
        int lo=0,la=0,lb=0,po=0,pa=0,pb=0,extra=0;
        double maxAreaError=0;
        log->clear();
        for(int y=0;y<D;++y) for(int x=0;x<D;++x) {
            Result r=render(w->value(),h->value(),x,y);
            lo+=lost(r.off);la+=lost(r.aa);lb+=lost(r.binary);
            po+=r.missingOff;pa+=r.missingAA;pb+=r.missingBinary;
            extra+=r.extraAA;
            maxAreaError=qMax(maxAreaError,qAbs(r.area-r.measured));
            if(lost(r.aa)) log->appendPlainText(QString("AA lost: %1,%2").arg(x).arg(y));
        }
        log->appendPlainText(QString("1600 phases\nWhole shape lost OFF/ON/Binary: %1/%2/%3\nMissing occupied pixels (total) OFF/ON/Binary: %4/%5/%6\nAA extra pixels: %7\nMax AA area error: %8 px^2")
            .arg(lo).arg(la).arg(lb).arg(po).arg(pa).arg(pb).arg(extra).arg(maxAreaError));
    });
    single();
    dlg.resize(850,560);
    dlg.exec();
}
