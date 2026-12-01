#ifndef NPZ_COMPARE_VIEWER_H
#define NPZ_COMPARE_VIEWER_H
// Include after npzParser.h. Qt 5.9 / C++11.
#include <QtWidgets>
#include <memory>
#include <cstring>
#include <limits>
#include <exception>
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <stdexcept>
#include <vector>

class NpzCompareGridView : public QGraphicsView {
public:
    bool gridEnabled = true;
    QPoint marker = QPoint(-1,-1);
    NpzCompareGridView(QGraphicsScene* scene, QWidget* parent)
        : QGraphicsView(scene, parent) {}
protected:
    void drawForeground(QPainter* painter, const QRectF& exposed) override {
        QGraphicsView::drawForeground(painter, exposed);
        if(marker.x()>=0 && marker.y()>=0) {
            painter->save();
            QPen mark(QColor(255,140,0)); mark.setCosmetic(true); mark.setWidth(2);
            painter->setPen(mark); painter->setBrush(Qt::NoBrush);
            painter->drawRect(QRectF(marker.x(),marker.y(),1,1));
            const QPointF c=QPointF(marker)+QPointF(.5,.5);
            const qreal arm=24.0/qMax(qreal(.0001),transform().m11());
            painter->drawLine(QLineF(c.x()-arm,c.y(),c.x()+arm,c.y()));
            painter->drawLine(QLineF(c.x(),c.y()-arm,c.x(),c.y()+arm));
            painter->restore();
        }
        if (!gridEnabled || transform().m11() < 8.0 || scene()->items().isEmpty()) return;
        const QRectF r = exposed.intersected(sceneRect());
        if (r.isEmpty()) return;
        QPen pen(QColor(128,128,128,150));
        pen.setCosmetic(true); pen.setWidth(0);
        painter->save(); painter->setPen(pen);
        for (qreal x=std::ceil(r.left()); x<=r.right(); x+=1)
            painter->drawLine(QLineF(x,r.top(),x,r.bottom()));
        for (qreal y=std::ceil(r.top()); y<=r.bottom(); y+=1)
            painter->drawLine(QLineF(r.left(),y,r.right(),y));
        painter->restore();
    }
};

class NpzCompareViewer : public QDialog {
    struct Stats { quint64 diff=0, onlyA=0, onlyB=0, other=0; int maxDiff=0; QRect bounds; };
    std::unique_ptr<NpzMask> a_, b_;
    QLineEdit* paths_[2];
    NpzCompareGridView* views_[3] = {nullptr,nullptr,nullptr};
    QLineEdit* coords_[4];
    QCheckBox* grid_;
    QGraphicsScene* scenes_[3];
    QTableWidget* table_;
    QLabel* status_;
    QLabel* summary_;
    QLabel* pitchStatus_;
    bool syncing_=false;
    int channel_=-1;
    size_t diffIndex_=0;
    quint64 diffOrdinal_=0;
    QLabel* navStatus_=nullptr;
    QCheckBox* diffOnly_=nullptr;
    std::vector<Stats> stats_;
    static bool valid(const NpzMask& m) {
        const size_t lim=std::numeric_limits<size_t>::max();
        return m.width && m.height && m.channels &&
            m.width<=size_t(INT_MAX) && m.height<=size_t(INT_MAX) &&
            m.channels<=size_t(INT_MAX) && m.width<=lim/m.height &&
            m.channels<=lim/(m.width*m.height) &&
            m.pixels.size()==m.channels*m.width*m.height &&
            m.width*m.height<=size_t(INT_MAX)/4;
    }
    double pixelPitch() const {
        bool okSize=false, okNum=false;
        const double size=coords_[2]->text().toDouble(&okSize);
        const int num=coords_[3]->text().toInt(&okNum);
        return okSize && okNum && std::isfinite(size) && size>0 && num>0
            ? size/double(num) : 0.0;
    }
    void updatePitch() {
        const double pitch=pixelPitch();
        QString msg=pitch>0 ? tr("um_per_pixel: %1 | %2 nm/pixel")
            .arg(pitch,0,'f',9).arg(pitch*1000,0,'f',6)
            : tr("um_per_pixel: - (enter Size and NumPixel)");
        if(a_) {
            msg+=tr(" | Image: %1 x %2").arg(qulonglong(a_->width)).arg(qulonglong(a_->height));
            const int n=coords_[3]->text().toInt();
            if(n>0 && (size_t(n)!=a_->width || size_t(n)!=a_->height))
                msg+=tr(" | Warning: NumPixel differs from image dimensions");
        }
        pitchStatus_->setText(msg);
    }
    QString coordinateText(size_t x,size_t y) const {
        bool ox=false,oy=false;
        const double sx=coords_[0]->text().toDouble(&ox);
        const double sy=coords_[1]->text().toDouble(&oy);
        const double size=coords_[2]->text().toDouble();
        const double pitch=pixelPitch();
        if(!ox || !oy || !std::isfinite(sx) || !std::isfinite(sy) || pitch<=0 || !a_)
            return QString();
        return tr(" | um: (%1, %2)")
            .arg(sx-size/2.0+double(x)*pitch,0,'f',9)
            .arg(sy-size/2.0+double(a_->height-1-y)*pitch,0,'f',9);
    }
    void browse(int i) {
        QString p=QFileDialog::getOpenFileName(this,tr("Open NPZ"),paths_[i]->text(),tr("NPZ files (*.npz);;All files (*)"));
        if (!p.isEmpty()) paths_[i]->setText(p);
    }
    void compare(bool preserveView = false) {
        const int oldChannel = channel_;
        const QTransform oldTransform = views_[0]->transform();
        const QPointF oldCenter = views_[0]->mapToScene(views_[0]->viewport()->rect().center());
        const size_t oldWidth = a_ ? a_->width : 0;
        const size_t oldHeight = a_ ? a_->height : 0;
        if(paths_[0]->text().isEmpty() || paths_[1]->text().isEmpty()) return;
        try {
            std::unique_ptr<NpzMask> a(new NpzMask(loadNpzMask(QFile::encodeName(paths_[0]->text()).constData())));
            std::unique_ptr<NpzMask> b(new NpzMask(loadNpzMask(QFile::encodeName(paths_[1]->text()).constData())));
            if (!valid(*a)||!valid(*b)||a->width!=b->width||a->height!=b->height||a->channels!=b->channels)
                throw std::runtime_error("Invalid or incompatible dimensions/channel count");
            if (!a->layerIds.empty() && !b->layerIds.empty() && a->layerIds!=b->layerIds)
                throw std::runtime_error("Layer IDs/order differ");
            const size_t plane=a->width*a->height;
            std::vector<Stats> results(a->channels);
            int different=0;
            for(size_t c=0;c<a->channels;++c) {
                const auto* p=a->pixels.data()+c*plane;
                const auto* q=b->pixels.data()+c*plane;
                if(std::memcmp(p,q,plane)==0) continue;
                ++different;
                Stats& t=results[c];
                int xmin=int(a->width), ymin=int(a->height), xmax=-1,ymax=-1;
                for(size_t i=0;i<plane;++i) if(p[i]!=q[i]) {
                    ++t.diff;
                    if(p[i] && !q[i]) ++t.onlyA;
                    else if(!p[i] && q[i]) ++t.onlyB;
                    else ++t.other;
                    t.maxDiff=std::max(t.maxDiff,std::abs(int(p[i])-int(q[i])));
                    int x=int(i%a->width), y=int(i/a->width);
                    xmin=std::min(xmin,x); xmax=std::max(xmax,x);
                    ymin=std::min(ymin,y); ymax=std::max(ymax,y);
                }
                t.bounds=QRect(QPoint(xmin,ymin),QPoint(xmax,ymax));
            }
            a_=std::move(a); b_=std::move(b); stats_.swap(results);
            updatePitch();
            QSignalBlocker blocker(table_);
            table_->setRowCount(int(a_->channels));
            for(int c=0;c<table_->rowCount();++c) {
                const Stats& t=stats_[c];
                QStringList cells;
                cells<<QString::number(c)<<(t.diff?"Different":"Identical")
                     <<QString::number(t.diff)<<QString::number(100.0*double(t.diff)/double(plane),'f',6)
                     <<QString::number(t.onlyA)<<QString::number(t.onlyB)
                     <<QString::number(t.other)<<QString::number(t.maxDiff);
                for(int j=0;j<cells.size();++j) table_->setItem(c,j,new QTableWidgetItem(cells[j]));
            }
            summary_->setText(tr("Channels: %1 | Identical: %2 | Different: %3").arg(table_->rowCount()).arg(table_->rowCount()-different).arg(different));
            const bool restore = preserveView && oldChannel >= 0 &&
                oldChannel < table_->rowCount() && oldWidth == a_->width && oldHeight == a_->height;
            const int selected = restore ? oldChannel : 0;
            table_->setCurrentCell(selected,0);
            table_->selectRow(selected);
            display(selected);
            if (restore) {
                syncing_=true;
                for(int k=0;k<3;++k) {
                    views_[k]->setTransform(oldTransform);
                    views_[k]->centerOn(oldCenter);
                }
                syncing_=false;
            }
        } catch(const std::exception& e) {
            QMessageBox::warning(this,tr("Compare failed"),QString::fromLocal8Bit(e.what()));
        }
    }
    void navigateDiff(bool forward) {
        if(!a_ || channel_<0 || !stats_[channel_].diff) return;
        const size_t plane=a_->width*a_->height;
        const auto* p=a_->pixels.data()+size_t(channel_)*plane;
        const auto* q=b_->pixels.data()+size_t(channel_)*plane;
        size_t i=diffOrdinal_ ? diffIndex_ : (forward?plane-1:0);
        for(size_t n=0;n<plane;++n) {
            i=forward?(i+1==plane?0:i+1):(i==0?plane-1:i-1);
            if(p[i]!=q[i]) {
                const quint64 total=stats_[channel_].diff;
                diffOrdinal_=!diffOrdinal_?(forward?1:total):
                    forward?(diffOrdinal_==total?1:diffOrdinal_+1):
                    (diffOrdinal_==1?total:diffOrdinal_-1);
                diffIndex_=i;
                const QPoint pt(int(i%a_->width),int(i/a_->width));
                syncing_=true;
                for(int k=0;k<3;++k) {
                    views_[k]->marker=pt;
                    views_[k]->setTransform(QTransform::fromScale(20,20));
                    views_[k]->centerOn(QPointF(pt)+QPointF(.5,.5));
                    views_[k]->viewport()->update();
                }
                syncing_=false;
                navStatus_->setText(tr("Diff %1 / %2 | Pixel (%3, %4) | A: %5 B: %6")
                    .arg(diffOrdinal_).arg(total).arg(pt.x()).arg(pt.y()).arg(int(p[i])).arg(int(q[i])));
                return;
            }
        }
    }
    void display(int c) {
        if(!a_||c<0||size_t(c)>=a_->channels) return;
        int w=int(a_->width),h=int(a_->height);
        size_t plane=size_t(w)*h;
        const auto* p=a_->pixels.data()+size_t(c)*plane;
        const auto* q=b_->pixels.data()+size_t(c)*plane;
        QPixmap pix[3];
        for(int k=0;k<3;++k) {
            QImage img(w,h,QImage::Format_RGB32);
            if(img.isNull()) { status_->setText(tr("Image allocation failed")); return; }
            for(int y=0;y<h;++y) {
                QRgb* row=reinterpret_cast<QRgb*>(img.scanLine(y));
                for(int x=0;x<w;++x) {
                    size_t i=size_t(y)*w+x;
                    int v=p[i],u=q[i],g=255-(k==1?u:v);
                    row[x]= k==2 && diffOnly_->isChecked() && v==u ? qRgb(255,255,255) :
                        k!=2||v==u ? qRgb(g,g,g) :
                        !u?qRgb(229,57,53):!v?qRgb(37,99,235):qRgb(245,158,11);
                }
            }
            pix[k]=QPixmap::fromImage(img);
            if(pix[k].isNull()) {status_->setText(tr("Pixmap allocation failed"));return;}
        }
        channel_=c; diffOrdinal_=0; diffIndex_=0;
        navStatus_->setText(tr("Diff pixels: %1").arg(stats_[c].diff));
        syncing_=true;
        for(int k=0;k<3;++k) {
            views_[k]->marker=QPoint(-1,-1);
            scenes_[k]->clear(); scenes_[k]->addPixmap(pix[k]);
            QPen borderPen(QColor(0,160,100)); borderPen.setCosmetic(true); borderPen.setWidth(1);
            scenes_[k]->addRect(QRectF(0,0,w,h),borderPen,Qt::NoBrush);
            scenes_[k]->setSceneRect(0,0,w,h);
        }
        syncing_=false; fit(false);
        const Stats& t=stats_[c];
        status_->setText(t.diff?tr("Diff bounds: (%1,%2) - (%3,%4)").arg(t.bounds.left()).arg(t.bounds.top()).arg(t.bounds.right()).arg(t.bounds.bottom()):tr("Identical"));
    }
    void fit(bool diff) {
        if(channel_<0) return;
        QRectF r=scenes_[0]->sceneRect();
        if(diff && stats_[channel_].diff) r=QRectF(stats_[channel_].bounds).adjusted(-2,-2,2,2);
        syncing_=true;
        for(int k=0;k<3;++k) {views_[k]->resetTransform();views_[k]->fitInView(r,Qt::KeepAspectRatio);}
        syncing_=false;
    }
    void sync(int k) {
        if(syncing_) return;
        syncing_=true;
        QPointF center=views_[k]->mapToScene(views_[k]->viewport()->rect().center());
        for(int j=0;j<3;++j) if(j!=k) {views_[j]->setTransform(views_[k]->transform());views_[j]->centerOn(center);}
        syncing_=false;
    }
protected:
    bool eventFilter(QObject* obj,QEvent* e) override {
        for(int k=0;k<3;++k) if(channel_>=0 && views_[k] && obj==views_[k]->viewport()) {
            if(e->type()==QEvent::Wheel) {
                auto* ev=static_cast<QWheelEvent*>(e);
                if(ev->angleDelta().y()) {
                    qreal f=ev->angleDelta().y()>0?1.25:0.8;
                    qreal z=views_[k]->transform().m11()*f;
                    if(z>=0.0001&&z<=100) {views_[k]->scale(f,f);sync(k);}
                }
                return true;
            }
            if(e->type()==QEvent::Leave) QToolTip::hideText();
            if(e->type()==QEvent::MouseMove) {
                QPointF p=views_[k]->mapToScene(static_cast<QMouseEvent*>(e)->pos());
                if(p.x()>=0&&p.y()>=0&&p.x()<a_->width&&p.y()<a_->height) {
                    size_t x=size_t(p.x()),y=size_t(p.y());
                    size_t i=(size_t(channel_)*a_->height+y)*a_->width+x;
                    int v=a_->pixels[i],u=b_->pixels[i];
                    QString msg=tr("X: %1 Y: %2 | A: %3 B: %4 | A-B: %5").arg(qulonglong(x)).arg(qulonglong(y)).arg(v).arg(u).arg(v-u);
                    msg+=coordinateText(x,y);
                    status_->setText(msg);
                    QToolTip::showText(static_cast<QMouseEvent*>(e)->globalPos(),msg,views_[k]->viewport());
                } else {
                    QToolTip::hideText();
                }
            }
        }
        return QDialog::eventFilter(obj,e);
    }
public:
    explicit NpzCompareViewer(QWidget* parent=nullptr):QDialog(parent) {
        setWindowTitle(tr("NPZ Compare Viewer - Diff Navigation"));resize(1200,800);
        auto* layout=new QVBoxLayout(this);
        for(int i=0;i<2;++i) {
            auto* row=new QHBoxLayout;
            row->addWidget(new QLabel(i?"File B":"File A",this));
            paths_[i]=new QLineEdit(this);row->addWidget(paths_[i],1);
            auto* btn=new QPushButton(tr("Browse..."),this);row->addWidget(btn);
            connect(btn,&QPushButton::clicked,this,[this,i](){browse(i);});
            layout->addLayout(row);
        }
        auto* coordinates=new QHBoxLayout;
        const char* names[]={"Center X (um)","Center Y (um)","Size (um)","NumPixel"};
        for(int i=0;i<4;++i) {
            coordinates->addWidget(new QLabel(QString::fromLatin1(names[i]),this));
            coords_[i]=new QLineEdit(this);
            coords_[i]->setFocusPolicy(Qt::StrongFocus);
            coords_[i]->setReadOnly(false);
            coords_[i]->setMaximumWidth(120);
            coords_[i]->setPlaceholderText(i<2?"0.0":"Required");
            if(i<2) coords_[i]->setText("0");
            coordinates->addWidget(coords_[i]);
        }
        grid_=new QCheckBox(tr("Show Grid"),this);
        grid_->setChecked(true);coordinates->addWidget(grid_);
        layout->addLayout(coordinates);
        auto* buttons=new QHBoxLayout;
        auto* run=new QPushButton(tr("Compare"),this);
        auto* refresh=new QPushButton(tr("Refresh"),this);
        refresh->setToolTip(tr("Reload both NPZ files from disk and compare again"));
        refresh->setShortcut(QKeySequence(Qt::Key_F5));
        auto* full=new QPushButton(tr("Fit"),this);
        auto* diff=new QPushButton(tr("Fit Difference"),this);
        buttons->addWidget(run);buttons->addWidget(refresh);buttons->addWidget(full);buttons->addWidget(diff);
        layout->addLayout(buttons);
        auto* nav=new QHBoxLayout;
        auto* prev=new QPushButton(tr("Previous Diff"),this);
        auto* next=new QPushButton(tr("Next Diff"),this);
        diffOnly_=new QCheckBox(tr("Diff Only"),this);
        navStatus_=new QLabel(tr("Diff pixels: -"),this);
        nav->addWidget(prev);nav->addWidget(next);nav->addWidget(diffOnly_);
        nav->addWidget(navStatus_,1);layout->addLayout(nav);
        connect(prev,&QPushButton::clicked,this,[this](){navigateDiff(false);});
        connect(next,&QPushButton::clicked,this,[this](){navigateDiff(true);});
        connect(diffOnly_,&QCheckBox::toggled,this,[this](bool){
            if(channel_<0) return;
            const QTransform t=views_[0]->transform();
            const QPointF center=views_[0]->mapToScene(views_[0]->viewport()->rect().center());
            display(channel_);
            syncing_=true;
            for(int k=0;k<3;++k){views_[k]->setTransform(t);views_[k]->centerOn(center);}
            syncing_=false;
        });
        summary_=new QLabel(this);layout->addWidget(summary_);
        table_=new QTableWidget(0,8,this);
        table_->setHorizontalHeaderLabels(QStringList()<<"Channel"<<"Result"<<"Diff Pixels"<<"Diff (%)"<<"Only A"<<"Only B"<<"Other"<<"Max Diff");
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->setMaximumHeight(200);layout->addWidget(table_);
        auto* panels=new QHBoxLayout;
        for(int k=0;k<3;++k) {
            auto* col=new QVBoxLayout;
            col->addWidget(new QLabel(k==0?"File A":k==1?"File B":"Difference",this));
            scenes_[k]=new QGraphicsScene(this);
            views_[k]=new NpzCompareGridView(scenes_[k],this);
            views_[k]->setDragMode(QGraphicsView::ScrollHandDrag);
            views_[k]->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
            views_[k]->viewport()->setMouseTracking(true);
            col->addWidget(views_[k]);panels->addLayout(col,1);
        }
        for(int k=0;k<3;++k) {
            views_[k]->viewport()->installEventFilter(this);
            connect(views_[k]->horizontalScrollBar(),&QScrollBar::valueChanged,this,[this,k](int){if(channel_>=0)sync(k);});
            connect(views_[k]->verticalScrollBar(),&QScrollBar::valueChanged,this,[this,k](int){if(channel_>=0)sync(k);});
        }
        connect(grid_,&QCheckBox::toggled,this,[this](bool on){
            for(int k=0;k<3;++k) {views_[k]->gridEnabled=on;views_[k]->viewport()->update();}
        });
        layout->addLayout(panels,1);
        layout->addWidget(new QLabel(tr("Red: only A | Blue: only B | Orange: unequal nonzero | Gray: equal"),this));
        status_=new QLabel(this);layout->addWidget(status_);
        pitchStatus_=new QLabel(this);layout->addWidget(pitchStatus_);
        for(int i=0;i<4;++i)
            connect(coords_[i],&QLineEdit::textChanged,this,[this](){updatePitch();});
        updatePitch();
        connect(run,&QPushButton::clicked,this,[this](){compare();});
        connect(refresh,&QPushButton::clicked,this,[this](){compare(true);});
        connect(full,&QPushButton::clicked,this,[this](){fit(false);});
        connect(diff,&QPushButton::clicked,this,[this](){fit(true);});
        connect(table_,&QTableWidget::currentCellChanged,this,[this](int r,int,int,int){display(r);});
    }
};
inline NpzCompareViewer* openNpzCompareViewer(QWidget* parent=nullptr) {
    auto* v=new NpzCompareViewer(parent);
    v->setAttribute(Qt::WA_DeleteOnClose);
    v->show();
    return v;
}
#endif
