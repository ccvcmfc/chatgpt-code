// npzDataParser.h
#ifndef NPZ_DATA_PARSER_H
#define NPZ_DATA_PARSER_H
#include <QtCore>
#include <QtEndian>
#include <climits>
#include <zlib.h>
#include <vector>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <algorithm>
struct NpzData {
    int channels=0,width=0,height=0;
    bool isFloat32=false;
    std::vector<uint8_t> pixels;
    std::vector<float> floatPixels;
    size_t plane() const { return size_t(width)*height; }
    double value(size_t i) const { return isFloat32?double(floatPixels.at(i)):double(pixels.at(i))/255.; }
    QString text(size_t i) const { return isFloat32?QString::number(floatPixels.at(i),'g',9):QString::number(pixels.at(i)); }
};
namespace npzread {
inline void require(bool b,const char* msg) { if(!b) { throw std::runtime_error(msg); } }
inline quint16 u16(const char* p) { return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(p)); }
inline quint32 u32(const char* p) { return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(p)); }
inline QByteArray read(QFile& f,qint64 pos,qint64 n) { require(n>=0 && n<=INT_MAX && pos>=0 && pos<=f.size() && n<=f.size()-pos && f.seek(pos),"Invalid ZIP offset"); QByteArray b=f.read(n); require(b.size()==n,"Truncated ZIP"); return b; }
struct Stream {
    QFile& f; z_stream z{}; QByteArray in; quint64 left; bool compressed,ended=false; quint32 crc=crc32(0,Z_NULL,0); quint64 total=0;
    Stream(QFile& file,quint64 n,bool c):f(file),left(n),compressed(c) { if(c) { require(inflateInit2(&z,-MAX_WBITS)==Z_OK,"inflateInit failed"); } }
    ~Stream(){ if(compressed) { inflateEnd(&z); } }
    void get(char* p,size_t n) {
        while(n) {
            unsigned k=unsigned(std::min<size_t>(n,65536));
            if(!compressed) { require(left>=k && f.read(p,k)==k,"Truncated stored entry"); left-=k; }
            else {
                require(!ended,"Truncated NPY"); z.next_out=reinterpret_cast<Bytef*>(p); z.avail_out=k;
                while(z.avail_out) {
                    if(!z.avail_in && left) { in=f.read(qint64(std::min<quint64>(left,65536))); require(!in.isEmpty(),"Truncated compressed entry"); left-=in.size(); z.next_in=reinterpret_cast<Bytef*>(in.data()); z.avail_in=unsigned(in.size()); }
                    unsigned before=z.avail_out, input=z.avail_in; int rc=inflate(&z,Z_NO_FLUSH);
                    require(rc==Z_OK||rc==Z_STREAM_END,"Invalid DEFLATE stream");
                    if(rc==Z_STREAM_END) { ended=true; require(!z.avail_out,"Truncated NPY payload"); break; }
                    require(before!=z.avail_out||input!=z.avail_in,"Stalled DEFLATE stream");
                }
            }
            crc=crc32(crc,reinterpret_cast<const Bytef*>(p),k); total+=k; p+=k;n-=k;
        }
    }
    void finish(quint32 expected,quint32 bytes) {
        if(compressed && !ended) {
            char extra; z.next_out=reinterpret_cast<Bytef*>(&extra);z.avail_out=1;
            while(!ended) {
                if(!z.avail_in && left) { in=f.read(qint64(std::min<quint64>(left,65536)));require(!in.isEmpty(),"Truncated ZIP");left-=in.size();z.next_in=reinterpret_cast<Bytef*>(in.data());z.avail_in=unsigned(in.size()); }
                unsigned prev=z.avail_in; int rc=inflate(&z,Z_NO_FLUSH);require(z.avail_out==1,"Extra NPY data");require(rc==Z_OK||rc==Z_STREAM_END,"Invalid DEFLATE end");ended=rc==Z_STREAM_END;require(ended||prev!=z.avail_in,"Incomplete DEFLATE");
            }
        }
        require(!left && (!compressed||!z.avail_in) && crc==expected && total==bytes,"ZIP size/CRC mismatch");
    }
};
}
inline NpzData loadNpzData(const QString& path) {
    using namespace npzread;
    QFile f(path);require(f.open(QIODevice::ReadOnly),"Cannot open NPZ");
    qint64 start=std::max<qint64>(0,f.size()-65557);QByteArray tail=read(f,start,f.size()-start);int e=-1;
    for(int i=tail.size()-22;i>=0;--i) { if(u32(tail.constData()+i)==0x06054b50 && i+22+u16(tail.constData()+i+20)==tail.size()) { e=i;break; } }
    require(e>=0,"ZIP directory not found");const char* end=tail.constData()+e;
    require(u16(end+4)==0 && u16(end+6)==0 && u16(end+8)==u16(end+10) && u16(end+10)!=65535,"Unsupported multi-disk/ZIP64");
    qint64 pos=u32(end+16), limit=pos+u32(end+12);require(limit<=start+e,"Invalid directory");
    for(int j=0;j<u16(end+10);++j) {
        QByteArray h=read(f,pos,46);const char* p=h.constData();require(u32(p)==0x02014b50,"Invalid central entry");int nl=u16(p+28),xl=u16(p+30),cl=u16(p+32);require(pos+46+nl+xl+cl<=limit,"Invalid directory entry");QByteArray name=read(f,pos+46,nl);pos+=46+nl+xl+cl;
        if(name!="data.npy") { continue; }
        quint32 packed=u32(p+20),raw=u32(p+24),crc=u32(p+16),off=u32(p+42);int method=u16(p+10);require(!(u16(p+8)&1)&&(method==0||method==8)&&packed!=0xffffffffU&&raw!=0xffffffffU&&off!=0xffffffffU,"Unsupported ZIP entry");
        QByteArray local=read(f,off,30);require(u32(local.constData())==0x04034b50 && u16(local.constData()+8)==method,"Invalid local entry");qint64 payload=qint64(off)+30+u16(local.constData()+26)+u16(local.constData()+28);require(payload<=f.size() && packed<=f.size()-payload && f.seek(payload),"Invalid payload");
        Stream s(f,packed,method==8);char magic[8];s.get(magic,8);require(!std::memcmp(magic,"\x93NUMPY",6),"Invalid NPY");int version=uchar(magic[6]);require(version>=1&&version<=3,"Unsupported NPY version");char len[4];s.get(len,version==1?2:4);quint32 n=version==1?u16(len):u32(len);require(n>0&&n<=1048576,"Invalid NPY header length");QByteArray hdr(int(n),'\0');s.get(hdr.data(),n);QString hs=QString::fromLatin1(hdr);
        auto match=[&](const QString& re){return QRegularExpression(re).match(hs);};
        auto d=match("['\"]descr['\"]\\s*:\\s*['\"]([^'\"]+)['\"]");auto shape=match("['\"]shape['\"]\\s*:\\s*\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,?\\s*\\)");require(d.hasMatch()&&shape.hasMatch()&&match("['\"]fortran_order['\"]\\s*:\\s*False").hasMatch(),"Expected C-order CHW NPY");
        NpzData a;QString dtype=d.captured(1);a.isFloat32=dtype=="<f4"||dtype==">f4";require(a.isFloat32||dtype=="|u1"||dtype=="<u1"||dtype==">u1","Unsupported dtype");bool ok1,ok2,ok3;a.channels=shape.captured(1).toInt(&ok1);a.height=shape.captured(2).toInt(&ok2);a.width=shape.captured(3).toInt(&ok3);require(ok1&&ok2&&ok3&&a.channels>0&&a.height>0&&a.width>0,"Invalid dimensions");quint64 count=quint64(a.width)*a.height;require(count<=size_t(INT_MAX)/4 && count<=quint64(raw)/a.channels/(a.isFloat32?4:1),"NPY dimensions exceed payload");count*=a.channels;require(s.total+count*(a.isFloat32?4:1)==raw,"NPY payload size mismatch");
        if(a.isFloat32) { static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559,"IEEE float32 required");a.floatPixels.resize(size_t(count));s.get(reinterpret_cast<char*>(a.floatPixels.data()),size_t(count)*4);for(float& v:a.floatPixels) { if((dtype=="<f4")!=(Q_BYTE_ORDER==Q_LITTLE_ENDIAN)) { quint32 bits;std::memcpy(&bits,&v,4);bits=qbswap(bits);std::memcpy(&v,&bits,4); } require(std::isfinite(v)&&v>=0&&v<=1,"Invalid NPZ density"); } }
        else { a.pixels.resize(size_t(count));s.get(reinterpret_cast<char*>(a.pixels.data()),size_t(count)); }
        s.finish(crc,raw);return a;
    }
    throw std::runtime_error("data.npy not found");
}
#endif

// npzViewer.h
#ifndef NPZ_DENSITY_VIEWER_H
#define NPZ_DENSITY_VIEWER_H

#include <QtWidgets>
#include <memory>
#include <functional>
namespace npzui {
inline int grey(double v) { return int(std::max(0.,std::min(1.,v))*255+.5); }
struct Region {
    double cx=0,cy=0,size=0; int n=0;
    double pitch() const { return n>0?size/n:0; }
    double xmin() const { return cx-size/2; }
    double ymax() const { return cy+size/2; }
    QString coordinate(int x,int y) const { return pitch()>0?QString(" | lower-left um (%1,%2)").arg(xmin()+x*pitch(),0,'f',9).arg(ymax()-(y+1)*pitch(),0,'f',9):QString(); }
};
class RegionFields {
    QLineEdit* fields[4];
public:
    RegionFields(QHBoxLayout* l) { const char* names[]={"Center X (um)","Center Y (um)","Size (um)","NumPixel"};for(int i=0;i<4;++i) { l->addWidget(new QLabel(names[i]));fields[i]=new QLineEdit(i<2?"0":"");fields[i]->setMaximumWidth(125);l->addWidget(fields[i]); } }
    Region get() const { Region r;bool a,b,c,d;r.cx=fields[0]->text().toDouble(&a);r.cy=fields[1]->text().toDouble(&b);r.size=fields[2]->text().toDouble(&c);r.n=fields[3]->text().toInt(&d);if(!a||!b||!c||!d||!std::isfinite(r.cx)||!std::isfinite(r.cy)||!std::isfinite(r.size)||r.size<=0||r.n<=0) { r.size=0;r.n=0; } return r; }
    void onChange(QObject* owner,std::function<void()> fn) { for(auto* f:fields) { QObject::connect(f,&QLineEdit::textChanged,owner,[fn](){fn();}); } }
};
class View:public QGraphicsView {
public:
    std::function<void(int,int)> hover;std::function<void()> changed;QPoint marker=QPoint(-1,-1);bool grid=true;
    explicit View(QWidget* p=nullptr):QGraphicsView(p) { setScene(new QGraphicsScene(this));setDragMode(ScrollHandDrag);setTransformationAnchor(AnchorUnderMouse);setMouseTracking(true);viewport()->setMouseTracking(true);setRenderHint(QPainter::SmoothPixmapTransform,false);connect(horizontalScrollBar(),&QScrollBar::valueChanged,this,[this](){if(changed){changed();}});connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this](){if(changed){changed();}}); }
    void image(const QImage& im) { scene()->clear();scene()->addPixmap(QPixmap::fromImage(im));scene()->setSceneRect(0,0,im.width(),im.height());marker=QPoint(-1,-1);QPen pen(QColor(0,160,100));pen.setCosmetic(true);scene()->addRect(sceneRect(),pen,QBrush(Qt::NoBrush)); }
    void fit(const QRectF& r=QRectF()) { if(!sceneRect().isEmpty()) { resetTransform();fitInView(r.isEmpty()?sceneRect():r,Qt::KeepAspectRatio); } }
protected:
    void wheelEvent(QWheelEvent* e) override { double f=e->angleDelta().y()>0?1.25:.8;double z=transform().m11()*f;if(z>=.0001&&z<=100) { scale(f,f);if(changed){changed();} }e->accept(); }
    void mouseMoveEvent(QMouseEvent* e) override { QPointF p=mapToScene(e->pos());if(hover&&sceneRect().contains(p)&&p.x()<sceneRect().right()&&p.y()<sceneRect().bottom()) { hover(int(p.x()),int(p.y())); }QGraphicsView::mouseMoveEvent(e); }
    void drawForeground(QPainter* p,const QRectF& exposed) override { p->save();QPen pen(QColor(128,128,128,150));pen.setCosmetic(true);p->setPen(pen);QRectF r=exposed.intersected(sceneRect());if(grid&&transform().m11()>=8&&!r.isEmpty()) { for(double x=std::ceil(r.left());x<=r.right();++x){p->drawLine(QLineF(x,r.top(),x,r.bottom()));}for(double y=std::ceil(r.top());y<=r.bottom();++y){p->drawLine(QLineF(r.left(),y,r.right(),y));} }if(marker.x()>=0){pen.setColor(QColor(255,140,0));pen.setWidth(2);p->setPen(pen);p->drawRect(QRectF(marker.x(),marker.y(),1,1));}p->restore(); }
};
inline QLineEdit* fileRow(QVBoxLayout* l,const QString& name,const QString& filter) { auto* row=new QHBoxLayout;auto* path=new QLineEdit;auto* b=new QPushButton("Browse...");row->addWidget(new QLabel(name));row->addWidget(path,1);row->addWidget(b);l->addLayout(row);QObject::connect(b,&QPushButton::clicked,path,[path,filter](){QString s=QFileDialog::getOpenFileName(path,"Open file",path->text(),filter);if(!s.isEmpty()){path->setText(s);}});return path; }
inline void error(QWidget* w,const std::exception& e) { QMessageBox::warning(w,"Error",QString::fromLocal8Bit(e.what())); }
}
class NpzDataViewer:public QDialog {
    NpzData data_;QLineEdit* path_;QComboBox* channel_;QCheckBox* partial_;QLabel* status_;QLabel* pitch_;npzui::View* view_;std::unique_ptr<npzui::RegionFields> region_;
    void display() { int c=channel_->currentIndex();if(c<0){return;}QImage im(data_.width,data_.height,QImage::Format_RGB32);if(im.isNull()){status_->setText("Image allocation failed");return;}size_t base=size_t(c)*data_.plane();for(int y=0;y<data_.height;++y){auto* row=reinterpret_cast<QRgb*>(im.scanLine(y));for(int x=0;x<data_.width;++x){double v=data_.value(base+size_t(y)*data_.width+x);int g=255-npzui::grey(v);row[x]=partial_->isChecked()&&v>0&&v<1?qRgb(255,0,0):qRgb(g,g,g);}}view_->image(im);view_->fit();status_->setText(QString("%1 | %2 x %3").arg(data_.isFloat32?"float32":"uint8").arg(data_.width).arg(data_.height)); }
    void load(){try{NpzData next=loadNpzData(path_->text());data_=std::move(next);QSignalBlocker block(channel_);channel_->clear();for(int i=0;i<data_.channels;++i){channel_->addItem(QString("Channel %1").arg(i));}display();}catch(const std::exception& e){npzui::error(this,e);}}
public:
    explicit NpzDataViewer(QWidget* p=nullptr):QDialog(p){setWindowTitle("NPZ Viewer");resize(950,700);auto* l=new QVBoxLayout(this);path_=npzui::fileRow(l,"NPZ","NPZ (*.npz)");auto* r=new QHBoxLayout;region_.reset(new npzui::RegionFields(r));l->addLayout(r);auto* controls=new QHBoxLayout;auto* loadBtn=new QPushButton("Load");auto* fit=new QPushButton("Fit");channel_=new QComboBox;partial_=new QCheckBox("Highlight partial pixels");controls->addWidget(loadBtn);controls->addWidget(channel_);controls->addWidget(partial_);controls->addWidget(fit);l->addLayout(controls);view_=new npzui::View;l->addWidget(view_,1);status_=new QLabel;pitch_=new QLabel;l->addWidget(status_);l->addWidget(pitch_);region_->onChange(this,[this](){pitch_->setText(QString("um/pixel: %1").arg(region_->get().pitch(),0,'g',12));});connect(loadBtn,&QPushButton::clicked,this,[this](){load();});connect(channel_,static_cast<void(QComboBox::*)(int)>(&QComboBox::currentIndexChanged),this,[this](){display();});connect(partial_,&QCheckBox::toggled,this,[this](){display();});connect(fit,&QPushButton::clicked,this,[this](){view_->fit();});view_->hover=[this](int x,int y){int c=channel_->currentIndex();if(c>=0&&x<data_.width&&y<data_.height){size_t i=size_t(c)*data_.plane()+size_t(y)*data_.width+x;status_->setText(QString("Channel %1 | Pixel (%2,%3) | Value %4").arg(c).arg(x).arg(y).arg(data_.text(i))+region_->get().coordinate(x,y));}};}
};
inline NpzDataViewer* openNpzDataViewer(QWidget* parent=nullptr){auto* v=new NpzDataViewer(parent);v->setAttribute(Qt::WA_DeleteOnClose);v->show();return v;}
#endif

// npzCompareViewer.h
#ifndef NPZ_DENSITY_COMPARE_H
#define NPZ_DENSITY_COMPARE_H

namespace npzui {
struct Stats {
    size_t exact=0,diff=0,onlyA=0,onlyB=0;double maxError=0,absSum=0,sqSum=0,sumA=0,sumB=0;QRect bounds;
    void add(double a,double b,double tol,int x,int y){double e=std::abs(a-b);sumA+=a;sumB+=b;absSum+=e;sqSum+=e*e;maxError=std::max(maxError,e);if(e==0){++exact;}if(e>tol){++diff;QRect p(x,y,1,1);bounds=diff==1?p:bounds.united(p);if(a>0&&b==0){++onlyA;}else if(b>0&&a==0){++onlyB;}}}
    QString report(size_t n,double pitch) const {return QString("Exact: %1 | Within tolerance (incl. exact): %2 | Diff: %3 | Only A/B: %4/%5\nMax: %6 | MAE: %7 | RMSE: %8 | Sum A/B: %9 / %10 | Signed sum A-B: %11 | L1: %12 | Signed area (um^2): %13 | L1 area (um^2): %14").arg(qulonglong(exact)).arg(qulonglong(n-diff)).arg(qulonglong(diff)).arg(qulonglong(onlyA)).arg(qulonglong(onlyB)).arg(maxError,0,'g',10).arg(absSum/n,0,'g',10).arg(std::sqrt(sqSum/n),0,'g',10).arg(sumA,0,'g',12).arg(sumB,0,'g',12).arg(sumA-sumB,0,'g',12).arg(absSum,0,'g',12).arg(pitch>0?QString::number((sumA-sumB)*pitch*pitch,'g',12):"-").arg(pitch>0?QString::number(absSum*pitch*pitch,'g',12):"-");}
};
class ComparePanel:public QWidget {
    View* views_[3];QLabel* statsLabel_;QLabel* status_;QCheckBox* diffOnly_;bool syncing_=false;int w_=0,h_=0;double tol_=0;size_t cursor_=0;bool hasCursor_=false;Stats stats_;std::function<double(size_t)> a_,b_;std::function<QString(size_t)> ta_,tb_;Region region_;
    void sync(int k){if(syncing_){return;}syncing_=true;QPointF c=views_[k]->mapToScene(views_[k]->viewport()->rect().center());for(int j=0;j<3;++j){if(j!=k){views_[j]->setTransform(views_[k]->transform());views_[j]->centerOn(c);}}syncing_=false;}
    void inspect(int x,int y){if(!a_||x<0||y<0||x>=w_||y>=h_){return;}size_t i=size_t(y)*w_+x;status_->setText(QString("Pixel (%1,%2) | A: %3 B: %4 | A-B: %5").arg(x).arg(y).arg(ta_(i)).arg(tb_(i)).arg(a_(i)-b_(i),0,'g',12)+region_.coordinate(x,y));}
    void navigate(bool forward){if(!stats_.diff){return;}size_t n=size_t(w_)*h_,i=hasCursor_?cursor_:(forward?n-1:0);for(size_t k=0;k<n;++k){i=forward?(i+1)%n:(i?i-1:n-1);if(std::abs(a_(i)-b_(i))>tol_){cursor_=i;hasCursor_=true;QPoint p(int(i%w_),int(i/w_));syncing_=true;for(auto* v:views_){v->marker=p;v->setTransform(QTransform::fromScale(20,20));v->centerOn(QPointF(p)+QPointF(.5,.5));v->viewport()->update();}syncing_=false;inspect(p.x(),p.y());return;}}}
    void render(){if(!a_){return;}syncing_=true;for(int k=0;k<3;++k){QImage im(w_,h_,QImage::Format_RGB32);if(im.isNull()){syncing_=false;throw std::runtime_error("Image allocation failed");}for(int y=0;y<h_;++y){auto* row=reinterpret_cast<QRgb*>(im.scanLine(y));for(int x=0;x<w_;++x){size_t i=size_t(y)*w_+x;double a=a_(i),b=b_(i);int g=255-grey(k==1?b:a);bool d=std::abs(a-b)>tol_;row[x]=k!=2?qRgb(g,g,g):d?(b==0?qRgb(229,57,53):a==0?qRgb(37,99,235):qRgb(245,158,11)):diffOnly_->isChecked()?qRgb(255,255,255):qRgb(g,g,g);}}views_[k]->image(im);views_[k]->fit();}syncing_=false;}
public:
    explicit ComparePanel(QWidget* parent=nullptr):QWidget(parent){auto* l=new QVBoxLayout(this);auto* buttons=new QHBoxLayout;auto* prev=new QPushButton("Previous Diff");auto* next=new QPushButton("Next Diff");auto* fit=new QPushButton("Fit");auto* fd=new QPushButton("Fit Difference");diffOnly_=new QCheckBox("Diff Only");auto* grid=new QCheckBox("Grid");grid->setChecked(true);for(auto* b:{prev,next,fit,fd}){buttons->addWidget(b);}buttons->addWidget(diffOnly_);buttons->addWidget(grid);l->addLayout(buttons);auto* panels=new QHBoxLayout;for(int k=0;k<3;++k){auto* col=new QVBoxLayout;col->addWidget(new QLabel(k==0?"A / NPZ":k==1?"B / Reference":"Difference"));views_[k]=new View;col->addWidget(views_[k]);panels->addLayout(col,1);views_[k]->hover=[this](int x,int y){inspect(x,y);};views_[k]->changed=[this,k](){sync(k);};}l->addLayout(panels,1);statsLabel_=new QLabel;statsLabel_->setWordWrap(true);status_=new QLabel;l->addWidget(statsLabel_);l->addWidget(status_);l->addWidget(new QLabel("Red: only A | Blue: only B | Orange: unequal nonzero"));connect(prev,&QPushButton::clicked,this,[this](){navigate(false);});connect(next,&QPushButton::clicked,this,[this](){navigate(true);});connect(fit,&QPushButton::clicked,this,[this](){syncing_=true;for(auto* v:views_){v->fit();}syncing_=false;});connect(fd,&QPushButton::clicked,this,[this](){if(stats_.diff){syncing_=true;for(auto* v:views_){v->fit(QRectF(stats_.bounds).adjusted(-2,-2,2,2));}syncing_=false;}});connect(grid,&QCheckBox::toggled,this,[this](bool on){for(auto* v:views_){v->grid=on;v->viewport()->update();}});connect(diffOnly_,&QCheckBox::toggled,this,[this](){try{render();}catch(const std::exception& e){error(this,e);}});}
    void clear(){a_=nullptr;b_=nullptr;ta_=nullptr;tb_=nullptr;stats_=Stats();hasCursor_=false;statsLabel_->clear();status_->clear();for(auto* v:views_){v->scene()->clear();v->scene()->setSceneRect(QRectF());}}
    void set(int w,int h,double tol,const Region& r,std::function<double(size_t)> a,std::function<double(size_t)> b,std::function<QString(size_t)> ta,std::function<QString(size_t)> tb){clear();w_=w;h_=h;tol_=tol;region_=r;a_=a;b_=b;ta_=ta;tb_=tb;for(int y=0;y<h;++y){for(int x=0;x<w;++x){size_t i=size_t(y)*w+x;stats_.add(a_(i),b_(i),tol,x,y);}}statsLabel_->setText(stats_.report(size_t(w)*h,r.pitch()));render();}
};
inline double tolerance(QLineEdit* e){bool ok;double t=e->text().toDouble(&ok);npzread::require(ok&&std::isfinite(t)&&t>=0,"Invalid tolerance");return t;}
}
class NpzCompareViewer:public QDialog {
    NpzData a_,b_;QLineEdit *pa_,*pb_,*tol_;QComboBox* channel_;npzui::ComparePanel* panel_;std::unique_ptr<npzui::RegionFields> region_;QLabel* info_;
    void compare(){try{int c=channel_->currentIndex();if(c<0){return;}double t=npzui::tolerance(tol_);auto r=region_->get();if(r.n!=a_.width||r.n!=a_.height){r.n=0;}size_t base=size_t(c)*a_.plane();panel_->set(a_.width,a_.height,t,r,[this,base](size_t i){return a_.value(base+i);},[this,base](size_t i){return b_.value(base+i);},[this,base](size_t i){return a_.text(base+i);},[this,base](size_t i){return b_.text(base+i);});}catch(const std::exception& e){npzui::error(this,e);}}
    void load(){try{auto a=loadNpzData(pa_->text());auto b=loadNpzData(pb_->text());npzread::require(a.width==b.width&&a.height==b.height&&a.channels==b.channels,"Dimensions/channel count differ");panel_->clear();a_=std::move(a);b_=std::move(b);QSignalBlocker block(channel_);int old=channel_->currentIndex();channel_->clear();for(int i=0;i<a_.channels;++i){channel_->addItem(QString("Channel %1").arg(i));}channel_->setCurrentIndex(std::max(0,std::min(old,a_.channels-1)));info_->setText(QString("A: %1 | B: %2 | Comparison normalized to 0..1 | %3 channels").arg(a_.isFloat32?"float32":"uint8").arg(b_.isFloat32?"float32":"uint8").arg(a_.channels));compare();}catch(const std::exception& e){npzui::error(this,e);}}
public:
    explicit NpzCompareViewer(QWidget* parent=nullptr):QDialog(parent){resize(1250,800);setWindowTitle("NPZ Compare");auto* l=new QVBoxLayout(this);pa_=npzui::fileRow(l,"File A","NPZ (*.npz)");pb_=npzui::fileRow(l,"File B","NPZ (*.npz)");auto* r=new QHBoxLayout;region_.reset(new npzui::RegionFields(r));l->addLayout(r);auto* controls=new QHBoxLayout;auto* run=new QPushButton("Load / Refresh");run->setShortcut(QKeySequence(Qt::Key_F5));auto* apply=new QPushButton("Compare");channel_=new QComboBox;tol_=new QLineEdit("1e-6");controls->addWidget(run);controls->addWidget(channel_);controls->addWidget(new QLabel("Tolerance"));controls->addWidget(tol_);controls->addWidget(apply);l->addLayout(controls);info_=new QLabel;l->addWidget(info_);panel_=new npzui::ComparePanel;l->addWidget(panel_,1);connect(run,&QPushButton::clicked,this,[this](){load();});connect(apply,&QPushButton::clicked,this,[this](){compare();});connect(channel_,static_cast<void(QComboBox::*)(int)>(&QComboBox::currentIndexChanged),this,[this](){compare();});}
};
inline NpzCompareViewer* openNpzCompareViewer(QWidget* parent=nullptr){auto* v=new NpzCompareViewer(parent);v->setAttribute(Qt::WA_DeleteOnClose);v->show();return v;}
#endif

// npzCalibreCompareViewer.h
#ifndef NPZ_CALIBRE_COMPARE_H
#define NPZ_CALIBRE_COMPARE_H

#include <fstream>
#include <locale>
#include <sstream>
#include <string>
struct CalibreDensityData {
    std::vector<double> values;size_t records=0,outOfRange=0;double min=0,max=0;
};
inline CalibreDensityData loadCalibreDensity(const QString& path,const npzui::Region& r,int w,int h,double coordTol){
    using npzread::require;double p=r.pitch();require(r.n==w&&r.n==h&&std::isfinite(p)&&p>0&&std::isfinite(coordTol)&&coordTol>=0&&coordTol<p/4,"Invalid region or coordinate tolerance");
    std::ifstream f(QFile::encodeName(path).constData());f.imbue(std::locale::classic());require(bool(f),"Cannot open Calibre file");CalibreDensityData d;d.values.resize(size_t(w)*h,0);std::vector<uint8_t> seen(d.values.size(),0);std::string line;size_t lineNo=0;
    while(std::getline(f,line)){
        ++lineNo;if(line.find_first_not_of(" \t\r")==std::string::npos){continue;}
        std::istringstream in(line);in.imbue(std::locale::classic());double x1,y1,x2,y2,v;std::string extra;
        auto check=[&](bool ok,const char* msg){if(!ok){throw std::runtime_error(std::string(msg)+" at line "+std::to_string(lineNo));}};
        check(bool(in>>x1>>y1>>x2>>y2>>v)&&!(in>>extra),"Expected five numeric columns");check(std::isfinite(x1)&&std::isfinite(y1)&&std::isfinite(x2)&&std::isfinite(y2)&&std::isfinite(v),"Nonfinite value");
        double fx=(x1-r.xmin())/p,fy=(r.ymax()-y2)/p;check(fx>=-.5&&fx<w-.5&&fy>=-.5&&fy<h-.5,"Window outside region");int x=int(std::llround(fx)),y=int(std::llround(fy));double ex=r.xmin()+x*p,ey=r.ymax()-y*p;
        check(std::abs(x1-ex)<=coordTol&&std::abs(x2-(ex+p))<=coordTol&&std::abs(y2-ey)<=coordTol&&std::abs(y1-(ey-p))<=coordTol,"Window size or grid alignment mismatch");size_t i=size_t(y)*w+x;check(!seen[i],"Duplicate window");seen[i]=1;d.values[i]=v;if(!d.records){d.min=d.max=v;}else{d.min=std::min(d.min,v);d.max=std::max(d.max,v);}++d.records;if(v<0||v>1){++d.outOfRange;}
    }
    require(f.eof()&&!f.bad(),"Calibre read error");if(d.records<d.values.size()){d.min=std::min(d.min,0.);d.max=std::max(d.max,0.);}return d;
}
class NpzCalibreCompareViewer:public QDialog {
    NpzData a_;CalibreDensityData b_;QLineEdit *pa_,*pb_,*tol_,*coordTol_;QComboBox* channel_;npzui::ComparePanel* panel_;std::unique_ptr<npzui::RegionFields> region_;QLabel* info_;npzui::Region loadedRegion_;
    void compare(){try{int c=channel_->currentIndex();if(c<0||b_.values.empty()){return;}auto r=region_->get();npzread::require(r.cx==loadedRegion_.cx&&r.cy==loadedRegion_.cy&&r.size==loadedRegion_.size&&r.n==loadedRegion_.n,"Region changed: reload both files");size_t base=size_t(c)*a_.plane();panel_->set(a_.width,a_.height,npzui::tolerance(tol_),r,[this,base](size_t i){return a_.value(base+i);},[this](size_t i){return b_.values[i];},[this,base](size_t i){return a_.text(base+i);},[this](size_t i){return QString::number(b_.values[i],'g',16);});}catch(const std::exception& e){npzui::error(this,e);}}
    void load(){try{auto a=loadNpzData(pa_->text());npzread::require(a.isFloat32,"Calibre comparison requires float32 NPZ");auto r=region_->get();auto b=loadCalibreDensity(pb_->text(),r,a.width,a.height,npzui::tolerance(coordTol_));panel_->clear();a_=std::move(a);b_=std::move(b);loadedRegion_=r;QSignalBlocker block(channel_);int old=channel_->currentIndex();channel_->clear();for(int i=0;i<a_.channels;++i){channel_->addItem(QString("Channel %1").arg(i));}channel_->setCurrentIndex(std::max(0,std::min(old,a_.channels-1)));info_->setText(QString("Records: %1 | Implicit zero: %2 | Outside [0,1]: %3 | Min/max: %4 / %5 | um/pixel: %6").arg(qulonglong(b_.records)).arg(qulonglong(b_.values.size()-b_.records)).arg(qulonglong(b_.outOfRange)).arg(b_.min,0,'g',12).arg(b_.max,0,'g',12).arg(r.pitch(),0,'g',12));compare();}catch(const std::exception& e){npzui::error(this,e);}}
public:
    explicit NpzCalibreCompareViewer(QWidget* parent=nullptr):QDialog(parent){resize(1250,800);setWindowTitle("Calibre Density Compare");auto* l=new QVBoxLayout(this);pa_=npzui::fileRow(l,"NPZ","NPZ (*.npz)");pb_=npzui::fileRow(l,"Calibre","All files (*)");auto* r=new QHBoxLayout;region_.reset(new npzui::RegionFields(r));l->addLayout(r);auto* controls=new QHBoxLayout;auto* run=new QPushButton("Load / Refresh");auto* apply=new QPushButton("Compare");channel_=new QComboBox;tol_=new QLineEdit("1e-6");coordTol_=new QLineEdit("1e-7");controls->addWidget(run);controls->addWidget(channel_);controls->addWidget(new QLabel("Density tolerance"));controls->addWidget(tol_);controls->addWidget(new QLabel("Coordinate tolerance (um)"));controls->addWidget(coordTol_);controls->addWidget(apply);l->addLayout(controls);info_=new QLabel;l->addWidget(info_);panel_=new npzui::ComparePanel;l->addWidget(panel_,1);connect(run,&QPushButton::clicked,this,[this](){load();});connect(apply,&QPushButton::clicked,this,[this](){compare();});connect(channel_,static_cast<void(QComboBox::*)(int)>(&QComboBox::currentIndexChanged),this,[this](){compare();});}
};
inline NpzCalibreCompareViewer* openNpzCalibreCompareViewer(QWidget* parent=nullptr){auto* v=new NpzCalibreCompareViewer(parent);v->setAttribute(Qt::WA_DeleteOnClose);v->show();return v;}
#endif