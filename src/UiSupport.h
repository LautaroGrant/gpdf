#pragma once
#ifdef GPDF_PERF_PROBE
#include <QElapsedTimer>
#include <QDebug>
#endif
#include "PdfDocument.h"
#include "AppIdentity.h"
#include "SingleInstance.h"
#include <QCryptographicHash>
#include <QFormLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QThreadPool>
#include <QPointer>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>
#include <atomic>
#include <QTreeWidget>
#include <QTabWidget>
#include <QTextStream>
#include <QStandardPaths>
#include <QWidgetAction>
#include <QDoubleSpinBox>
#include <QApplication>
#include <QTranslator>
#include <QActionGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QIconEngine>
#include <QScrollArea>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QMenu>
#include <QMenuBar>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif
#include <QTimer>
#include <QColorDialog>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGridLayout>
#include <QSignalBlocker>
#include <QComboBox>
#include <QStylePainter>
#include <QStyleOptionComboBox>
#include <QSpinBox>
#include <QFontComboBox>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QDialogButtonBox>
#include <QAbstractItemView>
#include <QScreen>
#include <QShortcut>
#include <QFrame>
#include <QKeyEvent>
#include <QMimeData>
#include <QSettings>
#include <QDesktopServices>
#include <QUrl>
#include <QPrinter>
#include <QPrintDialog>
#include <QScopedValueRollback>
#include <QPrintPreviewDialog>
#include <QScrollBar>
#include <QCache>
#include <QTabBar>
#include <QProcess>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <memory>
#include <vector>
#include <QResizeEvent>
#include <QPaintEvent>
#include <cmath>
#include <limits>
#include <functional>
#include <algorithm>

class ReaderToolbarLayout : public QGridLayout {
public:
    using QGridLayout::QGridLayout;

    void setGeometry(const QRect& rect) override {
        QGridLayout::setGeometry(rect);
        auto* leftItem=itemAtPosition(0,0);
        auto* centerItem=itemAtPosition(0,1);
        auto* rightItem=itemAtPosition(0,2);
        if(!leftItem || !centerItem || !rightItem) return;
        auto* left=leftItem->widget();
        auto* center=centerItem->widget();
        auto* right=rightItem->widget();
        const int firstX=left->geometry().right()+1+spacing();
        const int lastX=right->x()-spacing()-center->width();
        if(firstX>lastX) return;
        const int centeredX=rect.x()+(rect.width()-center->width())/2;
        center->move(std::clamp(centeredX,firstX,lastX),center->y());
    }
};

class ReaderToolBar : public QToolBar {
public:
    using QToolBar::QToolBar;

    void setFlatBottom(bool enabled) {
        flatBottom=enabled;
        update();
    }
protected:
    void paintEvent(QPaintEvent* event) override {
        QToolBar::paintEvent(event);
        if(!flatBottom) return;

        QStyleOptionToolBar option;
        initStyleOption(&option);
        // Fusion moves the shadow up one row when it adds a highlight below it.
        const bool hasHighlight=option.positionOfLine==QStyleOptionToolBar::End ||
                                option.positionOfLine==QStyleOptionToolBar::OnlyOne;
        const int shadowY=option.rect.bottom()-int(hasHighlight);
        QPainter painter(this);
        painter.fillRect(option.rect.left(),shadowY,option.rect.width(),1,palette().brush(QPalette::Window));
    }
private:
    bool flatBottom=false;
};

class ReaderToolbarLeftLayout : public QHBoxLayout {
public:
    ReaderToolbarLeftLayout(QWidget* parent,QToolBar* toolbar,QWidget* searchButton,QWidget* separator)
        : QHBoxLayout(parent),toolbar(toolbar),searchButton(searchButton),separator(separator) {}

    void setGeometry(const QRect& rect) override {
        QHBoxLayout::setGeometry(rect);
        if(!toolbar->isAncestorOf(parentWidget())) return;
        const int start=parentWidget()->mapFrom(toolbar,QPoint()).x();
        const int end=separator->geometry().center().x();
        searchButton->move((start+end-searchButton->width())/2,searchButton->y());
    }
private:
    QToolBar* toolbar;
    QWidget* searchButton;
    QWidget* separator;
};

#ifdef Q_OS_WIN
// Disable only this window's transition animation while Qt restores its native frame.
class DocumentTabBar : public QTabBar {
    class CloseButton : public QAbstractButton {
    public:
        explicit CloseButton(QWidget* parent) : QAbstractButton(parent) {
            setFocusPolicy(Qt::NoFocus);
            setAttribute(Qt::WA_Hover);
        }
        QSize sizeHint() const override {
            return {style()->pixelMetric(QStyle::PM_TabCloseIndicatorWidth,nullptr,this),
                    style()->pixelMetric(QStyle::PM_TabCloseIndicatorHeight,nullptr,this)};
        }
    protected:
        void paintEvent(QPaintEvent*) override {
            QStyleOption option;
            option.initFrom(this);
            option.state |= QStyle::State_Selected;
            if(isDown()) option.state |= QStyle::State_Sunken;
            else if(underMouse()) option.state |= QStyle::State_Raised;
            QStylePainter painter(this);
            painter.drawPrimitive(QStyle::PE_IndicatorTabClose,option);
        }
    };
public:
    std::function<void(int,QPoint)> detachRequested;
    std::function<void(int,QPoint,bool)> dragMoved;
    std::function<void()> dragFinished;
    void cancelDocumentDrag() { draggingTab=false; if(dragFinished) dragFinished(); }
    void updateCloseButton(const QString& label) {
        const auto side=static_cast<ButtonPosition>(style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition,nullptr,this));
        const int active=currentIndex();
        for(int i=0;i<count();++i) {
            for(auto position:{LeftSide,RightSide}) {
                auto* button=tabButton(i,position);
                if(button && (i!=active || position!=side)) {
                    setTabButton(i,position,nullptr);
                    button->deleteLater();
                }
            }
        }
        if(active<0 || tabButton(active,side)) return;
        auto* button=new CloseButton(this);
        button->setAccessibleName(label);
        button->resize(button->sizeHint());
        connect(button,&QAbstractButton::clicked,this,[this]{ emit tabCloseRequested(currentIndex()); });
        setTabButton(active,side,button);
    }
protected:
    QSize tabSizeHint(int index) const override {
        auto size=QTabBar::tabSizeHint(index);
        size.setWidth(qMin(size.width(),240));
        size.setHeight(qMax(fontMetrics().height()+8,size.height()-8));
        return size;
    }
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()==Qt::MiddleButton) { middleTab=tabAt(event->position().toPoint()); event->accept(); return; }
        if(event->button()==Qt::LeftButton) { dragStart=event->position().toPoint(); draggingTab=tabAt(dragStart)>=0; }
        QTabBar::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        QTabBar::mouseMoveEvent(event);
        if(draggingTab && event->buttons().testFlag(Qt::LeftButton)
           && (event->position().toPoint()-dragStart).manhattanLength()>=QApplication::startDragDistance() && dragMoved)
            dragMoved(currentIndex(),event->globalPosition().toPoint(),!rect().adjusted(-12,-12,12,12).contains(event->position().toPoint()));
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if(event->button()==Qt::MiddleButton) {
            const int index=tabAt(event->position().toPoint());
            if(index>=0 && index==middleTab) emit tabCloseRequested(index);
            middleTab=-1; event->accept(); return;
        }
        const bool detach=event->button()==Qt::LeftButton && draggingTab
            && (event->position().toPoint()-dragStart).manhattanLength()>=QApplication::startDragDistance()
            && !rect().adjusted(-12,-12,12,12).contains(event->position().toPoint());
        const int index=currentIndex(); const QPoint position=event->globalPosition().toPoint();
        draggingTab=false;
        if(dragFinished) dragFinished();
        QTabBar::mouseReleaseEvent(event);
        if(detach && detachRequested) detachRequested(index,position);
    }
private:
    QPoint dragStart;
    bool draggingTab=false;
    int middleTab=-1;
};
class WindowTransitionsGuard {
    HWND hwnd; BOOL previous=FALSE; bool changed=false;
    using SetAttribute=HRESULT (WINAPI*)(HWND,DWORD,LPCVOID,DWORD);
    SetAttribute setAttribute=nullptr;
public:
    explicit WindowTransitionsGuard(HWND target):hwnd(target) {
        if(!hwnd) return;
        static HMODULE dwm=LoadLibraryW(L"dwmapi.dll");
        using GetAttribute=HRESULT (WINAPI*)(HWND,DWORD,PVOID,DWORD);
        auto getAttribute=dwm ? reinterpret_cast<GetAttribute>(GetProcAddress(dwm,"DwmGetWindowAttribute")) : nullptr;
        setAttribute=dwm ? reinterpret_cast<SetAttribute>(GetProcAddress(dwm,"DwmSetWindowAttribute")) : nullptr;
        if(getAttribute && setAttribute && SUCCEEDED(getAttribute(hwnd,DWMWA_TRANSITIONS_FORCEDISABLED,&previous,sizeof(previous)))) {
            BOOL disabled=TRUE; changed=SUCCEEDED(setAttribute(hwnd,DWMWA_TRANSITIONS_FORCEDISABLED,&disabled,sizeof(disabled)));
        }
    }
    ~WindowTransitionsGuard() { if(changed) setAttribute(hwnd,DWMWA_TRANSITIONS_FORCEDISABLED,&previous,sizeof(previous)); }
};
#endif

#ifdef Q_OS_WIN
inline void applyNativeWindowTheme(HWND hwnd,bool enabled) {
    static HMODULE dwm=LoadLibraryW(L"dwmapi.dll");
    using SetAttribute=HRESULT (WINAPI*)(HWND,DWORD,LPCVOID,DWORD);
    static auto setAttribute=dwm ? reinterpret_cast<SetAttribute>(GetProcAddress(dwm,"DwmSetWindowAttribute")) : nullptr;
    if(!setAttribute) return;
    BOOL dark=enabled;
    setAttribute(hwnd,20,&dark,sizeof(dark));
    // Explicit caption colors also update an already visible Windows 11 frame.
    COLORREF caption=enabled ? RGB(37,43,53) : RGB(243,244,246);
    COLORREF text=enabled ? RGB(229,231,235) : RGB(32,37,45);
    setAttribute(hwnd,35,&caption,sizeof(caption));
    setAttribute(hwnd,36,&text,sizeof(text));
    // Repaint the caption without recalculating the frame during Qt state transitions.
    if(!IsIconic(hwnd)) RedrawWindow(hwnd,nullptr,nullptr,RDW_FRAME|RDW_INVALIDATE|RDW_UPDATENOW);
}
#endif
// Keep drawing settings below their toolbar button instead of letting Qt
// choose an upward popup position.
class DownwardToolMenu : public QMenu {
    QPointer<QWidget> anchor;
public:
    explicit DownwardToolMenu(QWidget* button):QMenu(button),anchor(button) {}
protected:
    void showEvent(QShowEvent* event) override {
        QMenu::showEvent(event);
        positionBelowButton();
        // The Windows platform can adjust popup geometry after showEvent.
        QTimer::singleShot(0,this,[this]{ if(isVisible()) positionBelowButton(); });
    }
private:
    void positionBelowButton() {
        if(!anchor) return;
        auto position=anchor->mapToGlobal(QPoint(0,anchor->height()));
        if(auto screen=anchor->screen()) {
            auto available=screen->availableGeometry();
            position.setX(std::clamp(position.x(),available.left(),std::max(available.left(),available.right()-width()+1)));
        }
        move(position);
    }
};

// Shared vector geometry for the toolbar icon and the page cursor (24-unit grid).
inline void drawGpdfEraser(QPainter& painter) {
    QPainterPath body;
    body.moveTo(3,14); body.lineTo(13,4); body.lineTo(21,12);
    body.lineTo(12,21); body.lineTo(9,21); body.closeSubpath();
    painter.drawPath(body);
    painter.drawLine(QPointF(9,8),QPointF(17,16));
    painter.drawLine(QPointF(12,21),QPointF(21,21));
}

inline QCursor gpdfEraserCursor(qreal devicePixelRatio) {
    static QCursor cursor;
    static qreal cachedRatio=0;
    if(!qFuzzyCompare(cachedRatio,devicePixelRatio)) {
        cachedRatio=devicePixelRatio;
        QPixmap image(QSize(qRound(32*devicePixelRatio),qRound(32*devicePixelRatio)));
        image.setDevicePixelRatio(devicePixelRatio); image.fill(Qt::transparent);
        QPainter painter(&image); painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(32.0/24,32.0/24);
        // White halo and fill keep the silhouette visible on light and dark pages.
        painter.setPen(QPen(Qt::white,3.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        painter.setBrush(Qt::white); drawGpdfEraser(painter);
        painter.setPen(QPen(QColor("#20252d"),1.7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        drawGpdfEraser(painter); painter.end();
        cursor=QCursor(image,12,28);
    }
    return cursor;
}

class GpdfToolIcon : public QIconEngine {
    int tool;
    QColor drawingColor;
public:
    explicit GpdfToolIcon(int value,QColor selectedColor=QColor("#ffd232")):tool(value),drawingColor(selectedColor) {}
    QIconEngine* clone() const override { return new GpdfToolIcon(tool,drawingColor); }
    QPixmap pixmap(const QSize& size,QIcon::Mode mode,QIcon::State state) override {
        QPixmap image(size); image.fill(Qt::transparent);
        QPainter painter(&image); paint(&painter,QRect(QPoint(0,0),size),mode,state);
        return image;
    }
    void paint(QPainter* painter,const QRect& rect,QIcon::Mode mode,QIcon::State) override {
        painter->save(); painter->setRenderHint(QPainter::Antialiasing);
        double side=std::min(rect.width(),rect.height());
        painter->translate(rect.x()+(rect.width()-side)/2,rect.y()+(rect.height()-side)/2); painter->scale(side/24,side/24);
        QColor color=QApplication::palette().color(mode==QIcon::Disabled ? QPalette::Disabled : QPalette::Active,QPalette::ButtonText);
        painter->setPen(QPen(color,1.7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin)); painter->setBrush(Qt::NoBrush);
        QPainterPath path;
        if(tool>=10 && tool<=12) {
            auto page=[&](QRectF bounds){ painter->drawRoundedRect(bounds,1.2,1.2); };
            if(tool==10) { page(QRectF(6,2,12,7)); page(QRectF(6,12,12,10)); }
            else if(tool==11) page(QRectF(5,2,14,20));
            else { page(QRectF(2,4,9,16)); page(QRectF(13,4,9,16)); }
            painter->restore(); return;
        }
        if(tool==8 || tool==9) {
            if(tool==8) {
                painter->drawEllipse(QRectF(4,4,12,12));
                painter->drawLine(QPointF(14.5,14.5),QPointF(21,21));
            } else {
                painter->drawRoundedRect(QRectF(5,3,14,18),2,2);
                for(int y:{8,12,16}) painter->drawLine(QPointF(9,y),QPointF(15,y));
            }
            painter->restore(); return;
        }
        if(tool==7) { drawGpdfEraser(*painter); painter->restore(); return; }
        if(tool==6) {
            // Keep the arc in place; open the arrowhead inward like the reference.
            painter->translate(12,12); painter->rotate(-40); painter->translate(-12,-12);
            painter->drawArc(QRectF(5,5,14,14),0,280*16);
            painter->translate(19,12); painter->rotate(-20); painter->translate(-19,-12);
            path.moveTo(16,9); path.lineTo(19,12); path.lineTo(22,9);
            painter->drawPath(path); painter->restore(); return;
        }
        if(tool==0) { path.moveTo(5,3); path.lineTo(5,19); path.lineTo(9,15); path.lineTo(12,21); path.lineTo(15,19.5); path.lineTo(12,13.5); path.lineTo(18,13.5); path.closeSubpath(); painter->drawPath(path); }
        else if(tool==1) { path.moveTo(5,4); path.lineTo(19,4); path.quadTo(21,4,21,6); path.lineTo(21,15); path.quadTo(21,17,19,17); path.lineTo(10,17); path.lineTo(5,21); path.lineTo(5,17); path.quadTo(3,17,3,15); path.lineTo(3,6); path.quadTo(3,4,5,4); painter->drawPath(path); painter->drawLine(QPointF(7,8),QPointF(17,8)); painter->drawLine(QPointF(7,12),QPointF(14,12)); }
        else if(tool==2) {
            for(auto corner : {QPolygonF{{7,3},{3,3},{3,7}},QPolygonF{{17,3},{21,3},{21,7}},
                               QPolygonF{{3,17},{3,21},{7,21}},QPolygonF{{17,21},{21,21},{21,17}}}) painter->drawPolyline(corner);
            painter->drawLine(QPointF(8,8),QPointF(16,8));
            painter->drawLine(QPointF(12,8),QPointF(12,17));
            painter->drawLine(QPointF(10,17),QPointF(14,17));
        }
        else if(tool==3) { path.moveTo(4,16); path.lineTo(15,5); path.quadTo(17,3,19,5); path.quadTo(21,7,19,9); path.lineTo(8,20); path.lineTo(3,21); path.closeSubpath(); painter->drawPath(path); painter->drawLine(QPointF(13,7),QPointF(17,11)); painter->drawLine(QPointF(4,16),QPointF(8,20)); }
        else if(tool==5) { painter->drawLine(QPointF(6,4),QPointF(6,13)); painter->drawLine(QPointF(18,4),QPointF(18,13)); path.moveTo(6,13); path.cubicTo(6,21,18,21,18,13); painter->drawPath(path); }
        else { path.moveTo(7,15); path.lineTo(15,4); path.lineTo(21,9); path.lineTo(13,19); path.closeSubpath(); painter->drawPath(path); painter->drawLine(QPointF(6,16),QPointF(3,20)); painter->drawLine(QPointF(3,20),QPointF(9,20)); painter->drawLine(QPointF(9,20),QPointF(11,18)); }
        if(tool>=3) { auto indicator=drawingColor; indicator.setAlpha(255); painter->setPen(QPen(indicator,2.5,Qt::SolidLine,Qt::RoundCap)); painter->drawLine(QPointF(3,23),QPointF(21,23)); }
        painter->restore();
    }
};

class GpdfCommentDialog : public QInputDialog {
public:
    explicit GpdfCommentDialog(QWidget* parent,const QString& title,const QString& contents):QInputDialog(parent) {
        setWindowTitle(title); setLabelText(gpdfTr("Texto (Enter para guardar, Shift+Enter para nueva línea):"));
        setOption(QInputDialog::UsePlainTextEditForTextInput); setInputMode(QInputDialog::TextInput); setTextValue(contents);
        if(auto input=findChild<QPlainTextEdit*>()) {
            input->setLineWrapMode(QPlainTextEdit::WidgetWidth);
            input->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        }
        qApp->installEventFilter(this);
    }
    ~GpdfCommentDialog() override { qApp->removeEventFilter(this); }
protected:
    bool eventFilter(QObject* object,QEvent* event) override {
        auto input=qobject_cast<QPlainTextEdit*>(object);
        if(input && input->window()==this && event->type()==QEvent::KeyPress) {
            auto key=static_cast<QKeyEvent*>(event);
            if((key->key()==Qt::Key_Return || key->key()==Qt::Key_Enter) && !key->modifiers().testFlag(Qt::ShiftModifier)) { accept(); return true; }
        }
        return QInputDialog::eventFilter(object,event);
    }
};
static QString studyMultilineText(QWidget* parent,const QString& title,const QString& contents,bool* accepted) {
    GpdfCommentDialog dialog(parent,title,contents);
    *accepted=dialog.exec()==QDialog::Accepted;
    return dialog.textValue();
}


class SearchResultDelegate : public QStyledItemDelegate {
    mutable QCache<QString,QSize> hintCache{4*1024};
    int htmlRole;
public:
    explicit SearchResultDelegate(QObject* parent=nullptr,int role=Qt::UserRole):QStyledItemDelegate(parent),htmlRole(role) {}
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        QStyleOptionViewItem background(option); initStyleOption(&background,index); background.text.clear();
        auto style=option.widget ? option.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem,&background,painter,option.widget);
        if(option.state & QStyle::State_Selected) painter->fillRect(option.rect,option.palette.brush(QPalette::Highlight));
        QTextDocument text; text.setDefaultFont(option.font); text.setHtml(QString("<div style=\"color: %1\">%2</div>").arg(option.palette.color(option.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text).name(),index.data(htmlRole).toString())); text.setTextWidth(option.rect.width()-8);
        QAbstractTextDocumentLayout::PaintContext context; context.palette=option.palette;
        if(option.state & QStyle::State_Selected) context.palette.setColor(QPalette::Text,option.palette.color(QPalette::HighlightedText));
        painter->save(); painter->setClipRect(option.rect); painter->translate(option.rect.topLeft()+QPoint(4,2)); text.documentLayout()->draw(painter,context); painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        int width=option.widget ? option.widget->width()-12 : 240;
        QString html=index.data(htmlRole).toString();
        QString key=QString::number(width)+'|'+option.font.toString()+'|'+html;
        if(auto size=hintCache.object(key)) return *size;
        QTextDocument text; text.setDefaultFont(option.font); text.setHtml(html); text.setTextWidth(std::max(100,width));
        QSize size(width,int(std::ceil(text.size().height()))+4);
        hintCache.insert(key,new QSize(size),std::max<qsizetype>(1,(key.capacity()*sizeof(QChar)+sizeof(QSize)+1023)/1024)); return size;
    }
};

class ViewModeCombo : public QComboBox {
public:
    using QComboBox::QComboBox;
    void showPopup() override {
        QComboBox::showPopup();
        auto popup=view()->window();
        auto position=mapToGlobal(QPoint(0,height()));
        const auto available=screen()->availableGeometry();
        popup->resize(popup->width(),std::min(popup->height(),std::max(1,available.bottom()-position.y()+1)));
        popup->move(position);
    }
};

// Keep descriptive choices in the popup and accessibility tree; show only the icon on the toolbar.
class IconViewModeCombo : public ViewModeCombo {
protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this); QStyleOptionComboBox option; initStyleOption(&option);
        option.currentText.clear();
        painter.drawComplexControl(QStyle::CC_ComboBox,option);
        painter.drawControl(QStyle::CE_ComboBoxLabel,option);
    }
public:
    using ViewModeCombo::ViewModeCombo;
};

class TextResizeGrip : public QWidget {
    QPoint start;
    QSize original;
    QWidget* target;
public:
    explicit TextResizeGrip(QWidget* parent):QWidget(parent),target(parent) { setMouseTracking(true); setFixedSize(16,16); setCursor(Qt::SizeFDiagCursor); setToolTip(gpdfTr("Arrastrar para ampliar o reducir el recuadro")); }
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); p.setPen(QColor("#788694")); for(int i=4;i<=12;i+=4) p.drawLine(i,14,14,i); }
    void mousePressEvent(QMouseEvent* e) override { start=e->globalPosition().toPoint(); original=target->size(); e->accept(); }
    void mouseMoveEvent(QMouseEvent* e) override { if(e->buttons() & Qt::LeftButton) { auto delta=e->globalPosition().toPoint()-start; target->resize(original+QSize(delta.x(),delta.y())); } e->accept(); }
    void mouseReleaseEvent(QMouseEvent* e) override { e->accept(); }
};
class InlineTextBox : public QWidget {
public:
    std::function<void()> resized;
    explicit InlineTextBox(QWidget* parent):QWidget(parent) {}
protected:
    void resizeEvent(QResizeEvent* event) override { QWidget::resizeEvent(event); if(resized) resized(); }
};
