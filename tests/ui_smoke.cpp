#include "Window.h"
#include "UiFont.h"
#include <QFontInfo>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QPdfWriter>
#include <QHelpEvent>
#include <QToolTip>
#include <QTextLayout>
#include <QProcess>
#include <QDir>
#include <QElapsedTimer>
#include <QPrintPreviewWidget>
#include <QShowEvent>
#include <QContextMenuEvent>
#include <QAbstractNativeEventFilter>
#include <iostream>
#include <thread>
#include <stdexcept>

struct PageViewRenderTest {
    static int generation(const PageView* view) { return view->cacheGeneration; }
    static void dump(PageView* view) {
        const int page=view->pdf.pageIndex(); const QImage* cached=view->cache.object(page);
        int ink=0; if(cached) for(int y=0;y<cached->height();++y) for(int x=0;x<cached->width();++x) if(cached->pixelColor(x,y).lightness()<100) ++ink;
        std::cout<<"CACHE page="<<page<<" cached="<<bool(cached)<<" ink="<<ink<<" pending="<<view->pendingRenders.contains(page)<<" stale="<<view->stalePages.contains(page)
                 <<" visible="<<view->visibleFirst<<","<<view->visibleLast<<" generation="<<view->cacheGeneration<<" workers="<<view->workers.activeThreadCount()<<"\n"<<std::flush;
    }
};

// Limit recursion so a regression reports failure instead of hanging the test.
struct ViewportResizeProbe : QObject {
    PageView* view;
    int count=0;
    bool runaway=false;
    explicit ViewportResizeProbe(PageView* target):view(target) {}
    bool eventFilter(QObject* object,QEvent* event) override {
        if(event->type()==QEvent::Resize) {
            if(++count>200) runaway=true;
            else view->setViewportSize(static_cast<QWidget*>(object)->size());
        }
        return false;
    }
};

#ifdef Q_OS_WIN
class FullscreenFrameWatch : public QAbstractNativeEventFilter {
public:
    HWND hwnd=nullptr; RECT expected{}; bool collapsed=false; int observed=0;
    bool nativeEventFilter(const QByteArray&,void* message,qintptr*) override {
        auto msg=static_cast<MSG*>(message);
        if(msg->hwnd==hwnd && msg->message==WM_WINDOWPOSCHANGED) {
            RECT actual{}; if(GetWindowRect(hwnd,&actual) && IsWindowVisible(hwnd)) {
                ++observed;
                if(IsIconic(hwnd) || actual.right-actual.left<expected.right-expected.left-32 || actual.bottom-actual.top<expected.bottom-expected.top-32) collapsed=true;
            }
        }
        return false;
    }
};
#endif

int main(int argc,char** argv) {
    QApplication app(argc,argv); app.setStyle("Fusion"); app.setFont(gpdfUiFont());
    if(app.arguments().size()>=3 && app.arguments()[1]=="--instance-client") {
        SingleInstance client(app.arguments()[2]);
        return client.start(app.arguments().mid(3))==SingleInstance::Forwarded ? 0 : 2;
    }
    try {
        auto require=[](bool ok,const char* message){ if(!ok) throw std::runtime_error(message); };
        if(app.arguments().size()==4 && app.arguments()[1]=="--selection-probe") {
            PdfDocument document; require(document.open(app.arguments()[2]),"open selection probe");
            PageView canvas(document); canvas.newDocument(); canvas.setMode(PageView::Single);
            canvas.setViewportSize({900,1100}); canvas.setFit(PageView::Page);
            QDir().mkpath(app.arguments()[3]); int checked=0;
            for(int page=0;page<document.pageCount();++page) {
                require(document.setPage(page),"activate probe page");
                for(const auto& query:{"DATOS","Nombre","SINIESTRO","Documento","Localidad"}) {
                    auto matches=document.searchPage(page,query); if(matches.isEmpty()) continue;
                    auto point=matches.first().rectangles.first().center();
                    for(int turn=0;turn<4;++turn) {
                        canvas.setRotation(turn); auto device=canvas.devicePoint(point);
                        QMouseEvent twice(QEvent::MouseButtonDblClick,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                        QApplication::sendEvent(&canvas,&twice);
                        auto word=document.selectionText(canvas.first,canvas.last);
                        require(word.contains(query,Qt::CaseInsensitive),"real PDF double click selects the complete word");
                        QMouseEvent release(QEvent::MouseButtonRelease,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                        QApplication::sendEvent(&canvas,&release);
                        QMouseEvent third(QEvent::MouseButtonPress,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                        QApplication::sendEvent(&canvas,&third); QApplication::sendEvent(&canvas,&release);
                        auto line=document.selectionText(canvas.first,canvas.last);
                        require(line.contains(word) && !line.contains('\n') && !line.contains('\r'),"real PDF triple click stays on the visual line");
                        if(QString(query)=="DATOS") require(line.size()>word.size(),"real PDF triple click extends beyond the word");
                        if(page==0 && turn==0 && QString(query)=="DATOS") {
                            canvas.show(); app.processEvents(); canvas.workers.waitForDone(); app.processEvents();
                            require(canvas.grab().save(app.arguments()[3]+"/line-selection.png"),"save real PDF selection preview");
                        }
                        ++checked;
                    }
                }
            }
            require(checked>0,"selection probe found text");
            std::cout<<"PASS: "<<checked<<" real PDF word/line click checks across "<<document.pageCount()<<" pages and four rotations.\n";
            return 0;
        }
        if(app.arguments().size()==4 && app.arguments()[1]=="--spread-render-probe") {
            QTemporaryDir settingsDirectory;
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settingsDirectory.path());
            Window reader; reader.show(); reader.activateWindow();
            reader.openDocument(app.arguments()[2]);
            PageView* canvas=nullptr;
            for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            require(canvas && canvas->pdf.loaded(),"spread probe opens requested PDF");
            auto mode=reader.findChild<QComboBox*>("viewMode");
            auto search=reader.findChild<QAction*>("searchAction");
            auto annotations=reader.findChild<QAction*>("toggleAnnotations");
            const auto output=app.arguments()[3]; QDir().mkpath(output);
            auto ocr=reader.findChild<QAction*>("ocrDocumentAction");
            QElapsedTimer ocrReady; ocrReady.start();
            while(!ocr->isEnabled() && ocrReady.elapsed()<2500) app.processEvents(QEventLoop::AllEvents,20);
            std::cout<<"OCR available="<<ocr->isEnabled()<<"\n";
            if(ocr->isEnabled()) ocr->trigger();
            reader.findChild<QSpinBox*>("pageNumber")->setValue(std::min(17,canvas->pdf.pageCount()));
            for(bool night:{false,true}) for(bool openAfter:{false,true}) for(int width:{1280,960,800}) for(bool bothPanels:{false,true}) {
                if(canvas->darkMode!=night) reader.findChild<QAction*>("darkModeAction")->trigger();
                reader.resize(width,850); search->setChecked(false); annotations->setChecked(bothPanels);
                mode->setCurrentIndex(0); app.processEvents();
                if(!openAfter) search->setChecked(true);
                mode->setCurrentIndex(2);
                if(openAfter) search->setChecked(true);
                const int first=canvas->pdf.pageIndex()/2*2;
                auto ink=[&](int page) {
                    auto bounds=canvas->pageRects[page].toAlignedRect().intersected(canvas->visibleRegion().boundingRect());
                    if(bounds.isEmpty()) return 0;
                    auto pixels=canvas->grab(bounds).toImage(); int count=0;
                    for(int y=4;y<pixels.height()-4;++y) for(int x=4;x<pixels.width()-4;++x)
                        if(pixels.pixelColor(x,y).lightness()<150) ++count;
                    return count;
                };
                QElapsedTimer deadline; deadline.start();
                int left=0,right=0;
                do { app.processEvents(QEventLoop::AllEvents,20); left=ink(first); right=ink(first+1); } while((left<100 || right<100) && deadline.elapsed()<5000);
                const auto name=QString("spread-%1-%2-night%3-after%4").arg(width).arg(bothPanels).arg(night).arg(openAfter);
                require(reader.grab().save(output+"/"+name+".png"),"save spread rendering evidence");
                std::cout<<name.toStdString()<<" left="<<left<<" right="<<right<<" scale="<<canvas->effectiveScale<<" viewport="<<reader.findChild<QScrollArea*>()->viewport()->width()<<"\n";
                require(left>=100 && right>=100,"both pages retain rendered text with search panel open");
            }
            reader.resize(1280,850); annotations->setChecked(false); search->setChecked(true); mode->setCurrentIndex(2);
            app.processEvents();
            reader.findChild<QAction*>("darkModeAction")->setShortcut(QKeySequence("F9"));
            reader.activateWindow(); app.processEvents();
            canvas->setFocus();
            for(int burst=0;burst<4;++burst) {
                for(int toggle=0;toggle<21;++toggle) {
                    const bool wasDark=canvas->darkMode;
                    auto receiver=QApplication::focusWidget(); if(!receiver) receiver=canvas;
                    QKeyEvent key(QEvent::KeyPress,Qt::Key_F9,Qt::NoModifier);
                    QApplication::sendEvent(receiver,&key);
                    require(canvas->darkMode!=wasDark,"F9 switches the theme during rapid switching probe");
                    if(toggle%2) app.processEvents(QEventLoop::AllEvents,1);
                }
                QElapsedTimer deadline; deadline.start();
                while(deadline.elapsed()<1500) app.processEvents(QEventLoop::AllEvents,20);
                auto screenshot=reader.grab();
                require(screenshot.save(output+QString("/rapid-f9-%1.png").arg(burst)),"save rapid theme switching evidence");
                for(int page=canvas->pdf.pageIndex()/2*2;page<std::min(canvas->pdf.pageCount(),canvas->pdf.pageIndex()/2*2+2);++page) {
                    auto image=canvas->grab(canvas->pageRects[page].toAlignedRect()).toImage(); int ink=0;
                    for(int y=8;y<image.height()-8;++y) for(int x=8;x<image.width()-8;++x) if(image.pixelColor(x,y).lightness()<150) ++ink;
                    std::cout<<"F9 burst="<<burst<<" night="<<canvas->darkMode<<" page="<<page<<" ink="<<ink<<"\n";
                    require(ink>100,"rapid F9 theme switching keeps page text visible with search open");
                }
            }
            if(!canvas->darkMode) reader.findChild<QAction*>("darkModeAction")->trigger();
            search->setChecked(true); annotations->setChecked(false); reader.resize(1280,850); mode->setCurrentIndex(2);
            reader.findChild<QSpinBox*>("pageNumber")->setValue(17);
            for(int spread=16;spread<std::min(40,canvas->pdf.pageCount()-1);spread+=2) {
                require(canvas->pdf.pageIndex()==spread,"forward spread navigation reaches requested page");
                QElapsedTimer deadline; deadline.start();
                int left=0,right=0;
                auto countInk=[&](int page) {
                    auto image=canvas->grab(canvas->pageRects[page].toAlignedRect()).toImage(); int ink=0;
                    for(int y=8;y<image.height()-8;++y) for(int x=8;x<image.width()-8;++x) if(image.pixelColor(x,y).lightness()<150) ++ink;
                    return ink;
                };
                do { app.processEvents(QEventLoop::AllEvents,20); left=countInk(spread); right=countInk(spread+1); } while((left<100 || right<100) && deadline.elapsed()<5000);
                const auto name=QString("forward-pages-%1-%2").arg(spread+1).arg(spread+2);
                reader.grab().save(output+"/"+name+".png");
                std::cout<<name.toStdString()<<" left="<<left<<" right="<<right<<"\n";
                require(left>100 && right>100,"night search OCR navigation from page 17 keeps both pages visible");
                reader.findChild<QAction*>("goNext")->trigger();
            }
            auto query=reader.findChild<QLineEdit*>("searchInput");
            auto results=reader.findChild<QListWidget*>("searchResults");
            auto status=reader.findChild<QLabel*>("searchStatus");
            query->setText("fantasia"); QMetaObject::invokeMethod(query,"returnPressed");
            QElapsedTimer searchWait; searchWait.start();
            while(!status->text().contains("resultados en") && searchWait.elapsed()<90000) app.processEvents(QEventLoop::AllEvents,20);
            std::cout<<"Search after OCR: "<<status->text().toStdString()<<" rows="<<results->count()<<"\n"<<std::flush;
            require(results->count()>0 && status->text().contains("resultados en"),"complete full-book fantasia search after OCR");
            for(int row=0;row<results->count();++row) {
                results->setCurrentRow(row);
                const int spread=canvas->pdf.pageIndex()/2*2;
                QElapsedTimer settle; settle.start();
                while(settle.elapsed()<700) app.processEvents(QEventLoop::AllEvents,20);
                int ink=0; QElapsedTimer rasterWait; rasterWait.start();
                do {
                    app.processEvents(QEventLoop::AllEvents,20);
                    auto image=canvas->grab(canvas->pageRects[canvas->pdf.pageIndex()].toAlignedRect()).toImage(); ink=0;
                    for(int y=8;y<image.height()-8;++y) for(int x=8;x<image.width()-8;++x) if(image.pixelColor(x,y).lightness()<100) ++ink;
                } while(ink<100 && rasterWait.elapsed()<5000);
                reader.grab().save(output+QString("/fantasia-result-%1-page-%2.png").arg(row).arg(canvas->pdf.pageIndex()+1));
                std::cout<<"Search result="<<row<<" page="<<canvas->pdf.pageIndex()+1<<" ink="<<ink<<"\n"<<std::flush;
                if(ink<=100) {
                    PageViewRenderTest::dump(canvas);
                    auto direct=canvas->pdf.renderPage(canvas->pdf.pageIndex(),1.0);
                    int directInk=0; for(int y=0;y<direct.height();++y) for(int x=0;x<direct.width();++x) if(direct.pixelColor(x,y).lightness()<100) ++directInk;
                    direct.save(output+"/direct-after-search.png");
                    std::cout<<"DIRECT ink="<<directInk<<" null="<<direct.isNull()<<" visible="<<canvas->visibleRegion().boundingRect().width()<<","<<canvas->visibleRegion().boundingRect().height()<<" rect="<<canvas->activeRect().width()<<","<<canvas->activeRect().height()<<"\n"<<std::flush;
                }
                require(ink>100,"search-result navigation retains rendered page text after full-book search");
            }
            std::cout<<"PASS: real PDF two-page rendering with search and annotation panels at three window widths.\n";
            return 0;
        }
        if(app.arguments().size()==3 && app.arguments()[1]=="--theme-panels-probe") {
            QTemporaryDir settingsDirectory;
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settingsDirectory.path());
            // Start under a dark system palette with the application's light mode selected.
            auto systemPalette=app.palette();
            systemPalette.setColor(QPalette::Window,QColor("#252b35"));
            app.setPalette(systemPalette);
            QSettings themeSettings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
            themeSettings.setValue("reading/darkMode",false);
            Window reader;
            const auto output=app.arguments()[2]; QDir().mkpath(output);
            reader.show();
            auto dark=reader.findChild<QAction*>("darkModeAction");
            auto search=reader.findChild<QAction*>("searchAction");
            auto annotations=reader.findChild<QAction*>("toggleAnnotations");
            require(dark && search && annotations,"panel probe actions available");
            auto check=[&](const QString& name,bool night) {
                search->setChecked(true); annotations->setChecked(true); app.processEvents();
                for(const auto* id:{"searchPanel","annotationsPanel"}) {
                    auto panel=reader.findChild<QWidget*>(id); require(panel && panel->isVisible(),"panel visible for pixel check");
                    const auto pixels=panel->grab().toImage();
                    // These margin pixels belong to the container, not its white input fields.
                    for(const auto point:{QPoint(2,2),QPoint(2,pixels.height()/2),QPoint(2,pixels.height()-3)}) {
                        const auto background=pixels.pixelColor(point);
                        require(night ? background.lightness()<80 : background.lightness()>200,"panel actually paints the selected theme");
                        require(background==panel->palette().color(QPalette::Window),"painted panel background matches palette");
                    }
                    for(auto label:panel->findChildren<QLabel*>())
                        require(night ? label->palette().color(QPalette::WindowText).lightness()>180 : label->palette().color(QPalette::WindowText).lightness()<100,"panel labels contrast with background");
                }
                require(reader.grab().save(output+"/"+name+".png"),"save panel theme evidence");
            };
            check("panels-light-startup",false);
            for(int cycle=0;cycle<2;++cycle) {
                dark->trigger(); check(QString("panels-dark-%1").arg(cycle),true);
                search->setChecked(false); annotations->setChecked(false);
                dark->trigger(); check(QString("panels-light-restored-%1").arg(cycle),false);
            }
            std::cout<<"PASS: search and annotation panel pixels, label contrast, dark-system startup and repeated hidden-panel theme changes.\n";
            return 0;
        }
        QString instanceKey="GPDF-test-"+QString::number(QCoreApplication::applicationPid());
        SingleInstance instance(instanceKey);
        require(instance.start({})==SingleInstance::Primary,"single instance becomes owner");
        QStringList delivered;
        instance.received=[&](QStringList paths){ delivered=paths; };
        QProcess client;
        QStringList expected{"C:/Documentos/Prueba con espacios y á.pdf","C:/Documentos/Segundo.pdf"};
        client.start(QCoreApplication::applicationFilePath(),QStringList{"--instance-client",instanceKey}+expected);
        QElapsedTimer ipcTimeout; ipcTimeout.start();
        while(client.state()!=QProcess::NotRunning && ipcTimeout.elapsed()<8000) { app.processEvents(); client.waitForFinished(10); }
        app.processEvents();
        require(client.state()==QProcess::NotRunning && client.exitCode()==0 && delivered==expected,"secondary process forwards Unicode document paths");
        QTemporaryDir directory;
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.path());
        // At this boundary, fitting without a vertical scrollbar overflows by a
        // few pixels, while fitting with it fits. Geometry must reach a fixed point.
        for(int extent:{14,17}) for(int variant:{0,1,2}) {
            PdfDocument sample;
            const bool continuous=variant==2;
            require(sample.createSample(continuous ? 1 : 2),"scrollbar threshold fixture");
            QScrollArea area; area.setFrameShape(QFrame::NoFrame); area.setAlignment(Qt::AlignHCenter);
            area.setStyleSheet(QString("QScrollArea { border: 0; } QScrollBar:vertical { width: %1px; } QScrollBar:horizontal { height: %1px; }").arg(extent));
            auto canvas=new PageView(sample); canvas->newDocument(); canvas->scale=1.75;
            canvas->setMode(continuous ? PageView::Continuous : PageView::Double);
            if(variant!=0) canvas->setFit(PageView::Width);
            area.setWidget(canvas);
            ViewportResizeProbe probe(canvas); area.viewport()->installEventFilter(&probe);
            const int width=continuous ? 700 : 1000,margin=continuous ? 36 : 32;
            const double spreadWidth=sample.pageSize().width()*(continuous ? 1 : 2);
            const double usable=width-(continuous ? 34 : 50);
            const int tall=qRound(sample.pageSize().height()*usable/spreadWidth)+margin;
            const int shortHeight=qRound(sample.pageSize().height()*(usable-extent)/spreadWidth)+margin;
            area.resize(width,(tall+shortHeight)/2); area.show();
            canvas->setViewportSize(area.viewport()->size());
            QElapsedTimer settle; settle.start();
            while(settle.elapsed()<100 && !probe.runaway) { app.processEvents(QEventLoop::AllEvents,10); QThread::msleep(1); }
            require(!probe.runaway && probe.count<20,"width fitting reaches stable geometry at scrollbar appearance threshold");
            const int settledGeneration=PageViewRenderTest::generation(canvas),settledCount=probe.count;
            settle.restart(); while(settle.elapsed()<80) { app.processEvents(QEventLoop::AllEvents,10); QThread::msleep(1); }
            require(PageViewRenderTest::generation(canvas)==settledGeneration && probe.count==settledCount,"idle fitting does not continuously invalidate pending rasters");
            require(area.horizontalScrollBar()->maximum()==0,"width fitting avoids a secondary horizontal scrollbar loop");
            for(int pass=0;pass<3;++pass) { canvas->grab(); app.processEvents(); canvas->workers.waitForDone(); app.processEvents(); }
            auto pixels=canvas->grab(canvas->activeRect().toAlignedRect()).toImage(); int ink=0;
            for(int y=0;y<pixels.height();++y) for(int x=0;x<pixels.width();++x) if(pixels.pixelColor(x,y).lightness()<100) ++ink;
            require(ink>100,"stable scrollbar fitting finishes rendering visible page text");
        }
        QString fixture=directory.path()+"/ui.pdf";
        QString output=argc>1 ? QString::fromLocal8Bit(argv[1]) : QString();
        if(!output.isEmpty()) QDir().mkpath(output);
        {
            PdfDocument pdf;
            require(pdf.createSample(5),"create fixture");
            require(pdf.note({60,680},"Comentario original"),"create note");
            require(pdf.freeText({60,620},"Texto original"),"create text");
            require(pdf.saveCopy(fixture),"save fixture");
            if(!output.isEmpty()) require(pdf.saveCopy(output+"/views-sample.pdf"),"save view demonstration");
        }
        {
            QTemporaryDir policySettings;
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,policySettings.path());
            const QString scanned=directory.path()+"/ocr-policy-scanned.pdf";
            {
                QPdfWriter writer(scanned); writer.setResolution(72);
                QImage image(320,180,QImage::Format_RGB32); image.fill(Qt::white);
                QPainter ink(&image); ink.setPen(Qt::black); ink.drawText(image.rect(),Qt::AlignCenter,"Scanned OCR policy test"); ink.end();
                QPainter painter(&writer);
                for(int i=0;i<16;++i) { if(i) writer.newPage(); painter.drawImage(QRect(30,30,320,180),image); }
            }
            Window reader; reader.show();
            auto timer=reader.findChild<QTimer*>("ocrTimer"); timer->stop();
            auto tick=[&]{ QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection); };
            auto automatic=reader.findChild<QAction*>("ocrPolicy0");
            auto always=reader.findChild<QAction*>("ocrPolicy1");
            auto disabled=reader.findChild<QAction*>("ocrPolicy2");
            auto bar=reader.findChild<QToolBar*>("ocrToolbar");
            auto apply=reader.findChild<QAction*>("ocrDocumentAction");
            auto offer=reader.findChild<QAction*>("ocrOfferAction");
            require(automatic && always && disabled && automatic->isChecked(),"OCR defaults to automatic with exclusive policy choices");
            reader.openDocument(scanned); tick();
            require(bar->isHidden() && offer->isVisible() && apply->isEnabled(),"automatic OCR offers scanned large document in the main toolbar");
            disabled->trigger(); tick();
            require(disabled->isChecked() && !automatic->isChecked() && bar->isHidden() && apply->isEnabled(),"disabled OCR hides offers but permits explicit manual OCR");
            reader.openDocument(fixture); reader.openDocument(scanned); tick();
            require(bar->isHidden(),"disabled OCR stays silent for newly opened documents");
            apply->trigger(); tick();
            require(!bar->isHidden() && !apply->isEnabled() && disabled->isChecked()
                    && reader.findChild<QLabel*>("ocrMessage")->text().contains("Aplicando OCR"),"manual OCR runs while the disabled policy remains selected");
            reader.findChild<QPushButton*>("ocrCancel")->click(); tick();
            require(bar->isHidden() && apply->isEnabled(),"cancelling manual OCR returns disabled mode to silence");
            always->trigger(); tick();
            require(always->isChecked() && !disabled->isChecked() && !bar->isHidden() && !apply->isEnabled()
                    && reader.findChild<QLabel*>("ocrMessage")->text().contains("Aplicando OCR"),"always OCR starts large scanned document without confirmation");
            disabled->trigger(); tick();
            require(bar->isHidden(),"disabling OCR cancels running recognition and suppresses late notifications");
            {
                Window restored; restored.findChild<QTimer*>("ocrTimer")->stop();
                require(restored.findChild<QAction*>("ocrPolicy2")->isChecked(),"OCR policy persists across windows");
                restored.openDocument(scanned);
                QMetaObject::invokeMethod(restored.findChild<QTimer*>("ocrTimer"),"timeout",Qt::DirectConnection);
                require(restored.findChild<QToolBar*>("ocrToolbar")->isHidden(),"persisted disabled mode opens scans silently");
            }
            automatic->trigger(); tick();
            require(bar->isHidden() && offer->isVisible() && apply->isEnabled(),"restoring automatic OCR offers the scan again");
            reader.openDocument(fixture); always->trigger();
            for(int i=0;i<20;++i) tick();
            require(bar->isHidden(),"always OCR retains native text without unnecessary recognition");
            automatic->trigger();
            auto controls=reader.findChild<QToolBar*>("centerTools");
            QList<QWidget*> targets={reader.findChild<QSpinBox*>("pageNumber"),reader.findChild<QSpinBox*>("zoomPercent"),
                reader.findChild<QListWidget*>("annotationList")->viewport(),reader.findChild<QListWidget*>("searchResults")->viewport()};
            for(auto action:controls->actions()) if(action->text()=="‹" || action->text()=="›" || action->text()=="−" || action->text()=="+") targets.append(controls->widgetForAction(action));
            for(auto target:targets) {
                require(target,"hover help target exists");
                QHelpEvent help(QEvent::ToolTip,QPoint(2,2),target->mapToGlobal(QPoint(2,2)));
                QToolTip::hideText(); QApplication::sendEvent(target,&help);
                require(!QToolTip::isVisible(),"page zoom search and annotation controls suppress hover help");
            }
        }
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.path());
        { QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("reading/darkMode",false); settings.setValue("shortcuts/highlightAction","Ctrl+H"); settings.setValue("shortcuts/saveFileAction","Ctrl+S"); settings.setValue("shortcuts/saveAsFileAction","Ctrl+Shift+S"); settings.setValue("shortcuts/goPage","Ctrl+G"); settings.setValue("shortcuts/editSelectedAnnotationAction","F2"); }
        {
            Window emptyWindow;
            emptyWindow.show();
            app.processEvents();
            require(!emptyWindow.findChild<QWidget*>("QMainWindowStatusBar"),"no unused description bar is created");
            for(const auto size:{QSize(800,600),QSize(640,480),QSize(1024,768)}) {
                emptyWindow.resize(size); app.processEvents(); app.processEvents();
                auto area=emptyWindow.findChild<QScrollArea*>();
                require(area->horizontalScrollBar()->maximum()==0 && area->verticalScrollBar()->maximum()==0,"empty start fits small viewport without scrolling");
            }
        }
        {
            const auto external=directory.path()+"/external.pdf";
            PdfDocument original; require(original.createSample(1) && original.saveCopy(external),"external replacement fixture");
            {
                Window target; target.show(); app.processEvents();
                auto hint=target.findChild<QLabel*>("fileDropHint");
                auto outline=target.findChild<QFrame*>("fileDropOutline");
                auto viewport=target.findChild<QScrollArea*>()->viewport();
                QMimeData invalid; invalid.setUrls({QUrl("https://example.com/file.pdf"),QUrl::fromLocalFile(directory.path())});
                QDragEnterEvent rejected(QPoint(30,30),Qt::CopyAction,&invalid,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(&target,&rejected);
                require(!rejected.isAccepted() && hint->isHidden() && outline->isHidden(),"invalid file drag keeps the preview hidden");
                QMimeData files; files.setUrls({QUrl::fromLocalFile(external),QUrl::fromLocalFile(external)});
                auto drop=[&](QWidget* surface) {
                    QDragEnterEvent enter(QPoint(30,30),Qt::CopyAction|Qt::MoveAction,&files,Qt::LeftButton,Qt::NoModifier);
                    QApplication::sendEvent(surface,&enter);
                    require(enter.isAccepted() && enter.dropAction()==Qt::CopyAction,"local PDF drag is accepted as copy");
                    require(hint->isVisible() && outline->isVisible() &&
                            outline->geometry()==QRect(viewport->mapTo(&target,QPoint()),viewport->size()),
                            "local PDF drag outlines the reading area");
                    QDropEvent event(QPointF(30,30),Qt::CopyAction|Qt::MoveAction,&files,Qt::LeftButton,Qt::NoModifier);
                    QApplication::sendEvent(surface,&event); app.processEvents();
                    require(hint->isHidden() && outline->isHidden(),"drop hides the preview");
                    require(event.isAccepted() && target.findChild<QTabBar*>("documentTabs")->count()==1,"PDF drop opens one document without duplicate tabs");
                };
                drop(viewport);
                drop(&target);
                QDragEnterEvent linkOnly(QPoint(30,30),Qt::LinkAction,&files,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(viewport,&linkOnly);
                require(linkOnly.isAccepted() && linkOnly.dropAction()==Qt::LinkAction && outline->isVisible(),
                        "link-only PDF drag advertises a non-destructive drop");
                QDragLeaveEvent leave;
                QApplication::sendEvent(viewport,&leave);
                require(hint->isHidden() && outline->isHidden(),"leaving hides both PDF drop indicators");
            }
            Window reader; reader.openDocument(external);
            PageView* canvas=nullptr;
            for(auto widget:reader.findChildren<QWidget*>()) if(auto candidate=dynamic_cast<PageView*>(widget)) canvas=candidate;
            require(canvas && !canvas->pdf.diskChanged(external),"unchanged file recognized");
            PdfDocument replacement; require(replacement.open(external) && replacement.freeText({70,500},"External replacement") && replacement.saveCopy(external),"replace open PDF externally");
            require(canvas->pdf.diskChanged(external),"external replacement detected");
            reader.openDocument(external);
            require(reader.findChild<QTabBar*>("documentTabs")->count()==1,"reopen keeps same tab");
            require(canvas->pdf.annotationContents(canvas->pdf.annotationCount()-1)=="External replacement","reopen reloads new contents");
            require(!canvas->pdf.diskChanged(external),"reloaded fingerprint updated");
        }

        {
            Window reader; reader.loadPath(fixture); reader.show(); app.processEvents();
            PageView* canvas=nullptr;
            for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            require(canvas,"selection context canvas available");
            auto dark=reader.findChild<QAction*>("darkModeAction");
            if(!dark->isChecked()) dark->trigger();
            app.processEvents();
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") {
                auto dwm=GetModuleHandleW(L"dwmapi.dll");
                using GetAttribute=HRESULT (WINAPI*)(HWND,DWORD,PVOID,DWORD);
                auto getAttribute=dwm ? reinterpret_cast<GetAttribute>(GetProcAddress(dwm,"DwmGetWindowAttribute")) : nullptr;
                COLORREF caption=0;
                if(getAttribute && SUCCEEDED(getAttribute(reinterpret_cast<HWND>(reader.winId()),35,&caption,sizeof(caption))))
                    require(caption==RGB(37,43,53),"visible title bar switches to explicit dark caption");
            }
#endif
            for(int index:{2,3}) {
                auto menu=reader.menuBar()->actions()[index]->menu();
                QMenu original;
                for(auto action:menu->actions()) {
                    if(action->isSeparator()) { original.addSeparator(); continue; }
                    auto expanded=action->shortcut().toString(QKeySequence::NativeText);
                    expanded.replace("Ctrl","Control").replace("Mayús","Mayúsculas").replace(QString::fromUtf8("←"),"Izquierda").replace(QString::fromUtf8("→"),"Derecha");
                    original.addAction(action->text()+(expanded.isEmpty() ? QString() : "\t"+expanded));
                }
                require(menu->sizeHint().width()<original.sizeHint().width(),"abbreviated shortcuts reduce Edit and Go menu widths");
                menu->popup(reader.mapToGlobal(QPoint(0,30))); app.processEvents();
                if(!output.isEmpty()) menu->grab().save(output+(index==2 ? "/compact-edit.png" : "/compact-go.png"));
                menu->hide();
            }
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") {
                for(bool night:{false,true}) {
                    if(dark->isChecked()!=night) dark->trigger();
                    for(bool maximized:{false,true}) {
                        if(maximized) reader.showMaximized(); else reader.showNormal();
                        app.processEvents();
                        for(int cycle=0;cycle<3;++cycle) {
                            if(cycle%2) ShowWindow(reinterpret_cast<HWND>(reader.winId()),SW_MINIMIZE); else reader.showMinimized(); app.processEvents();
                            require(reader.isMinimized(),"window minimizes for frame regression");
                            if(cycle%2) ShowWindow(reinterpret_cast<HWND>(reader.winId()),SW_RESTORE); else if(maximized) reader.showMaximized(); else reader.showNormal();
                            app.processEvents(); app.processEvents();
                            auto hwnd=reinterpret_cast<HWND>(reader.winId());
                            auto style=GetWindowLongPtrW(hwnd,GWL_STYLE);
                            TITLEBARINFO title{}; title.cbSize=sizeof(title);
                            require(!reader.isMinimized() && reader.isMaximized()==maximized,"restore retains requested normal or maximized state");
                            require((style & WS_CAPTION)==WS_CAPTION && GetTitleBarInfo(hwnd,&title)
                                && !(title.rgstate[0]&0x8000) && title.rcTitleBar.bottom>title.rcTitleBar.top,"caption stays visible after repeated minimize and restore");
                            require(!night ? GetMenu(hwnd)!=nullptr : !reader.menuBar()->isHidden(),"menu header survives restoring both themes");
                        }
                    }
                }
                reader.showNormal(); app.processEvents();
            }
#endif
            for(int choice:{4,0,1,2}) {
                canvas->first=0; canvas->last=5; canvas->setFocus();
                auto selected=canvas->pdf.selectionText(0,5); require(!selected.isEmpty(),"context fixture has selected text");
                int before=canvas->pdf.annotationCount(); bool shown=false;
                QTimer::singleShot(0,[&]{
                    auto menu=reader.findChild<QMenu*>("selectionContextMenu");
                    require(menu && menu->actions().size()==5,"selection menu contains three annotation actions, separator and copy");
                    auto actions=menu->actions();
                    require(actions[0]->text()=="Resaltar" && actions[1]->text()=="Resaltar secundario" && actions[2]->text()=="Subrayar" && actions[3]->isSeparator() && actions[4]->text()=="Copiar","selection context action order");
                    require(actions[1]->icon().pixmap(20,20).toImage()==QIcon(new GpdfToolIcon(4,canvas->secondaryHighlightColor)).pixmap(20,20).toImage(),"secondary highlight uses the selected color in the marker icon");
                    shown=true;
                    if(!output.isEmpty()) menu->grab().save(output+"/selection-context.png");
                    auto action=actions[choice]; menu->close(); action->trigger();
                });
                auto point=canvas->activeRect().center().toPoint();
                QContextMenuEvent event(QContextMenuEvent::Mouse,point,canvas->mapToGlobal(point));
                QApplication::sendEvent(canvas,&event);
                require(shown,"right click opens selected text menu");
                if(choice==4) require(QApplication::clipboard()->text()==selected && canvas->first==0 && canvas->last==5,"context copy preserves selection and copies text");
                else {
                    require(canvas->pdf.annotationCount()==before+1 && canvas->pdf.annotationType(before)==(choice==2 ? FPDF_ANNOT_UNDERLINE : FPDF_ANNOT_HIGHLIGHT),"context creates requested annotation");
                    if(choice==1) require(canvas->pdf.annotationColor(before).rgb()==canvas->secondaryHighlightColor.rgb(),"context uses secondary highlight color");
                    reader.findChild<QAction*>("undoAction")->trigger();
                    require(canvas->pdf.annotationCount()==before,"context annotation can be undone");
                }
            }
            dark->trigger(); app.processEvents();
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") {
                require(GetMenu(reinterpret_cast<HWND>(reader.winId()))!=nullptr,"light mode restores native menu");
                auto dwm=GetModuleHandleW(L"dwmapi.dll");
                using GetAttribute=HRESULT (WINAPI*)(HWND,DWORD,PVOID,DWORD);
                auto getAttribute=dwm ? reinterpret_cast<GetAttribute>(GetProcAddress(dwm,"DwmGetWindowAttribute")) : nullptr;
                COLORREF caption=0;
                if(getAttribute && SUCCEEDED(getAttribute(reinterpret_cast<HWND>(reader.winId()),35,&caption,sizeof(caption))))
                    require(caption==RGB(243,244,246),"day mode uses explicit light caption even with a dark system theme");
            }
#endif
            if(!output.isEmpty()) reader.grab().save(output+"/theme-light.png");
            canvas->resetSelection();
            auto point=canvas->activeRect().center().toPoint();
            QContextMenuEvent event(QContextMenuEvent::Mouse,point,canvas->mapToGlobal(point));
            QApplication::sendEvent(canvas,&event);
            require(!reader.findChild<QMenu*>("selectionContextMenu"),"no text menu without a selection");
        }

        if(app.arguments().contains("--interaction-probe")) {
            std::cout<<"PASS: title theme switching, compact menus, selection context copy/highlight/underline and undo."<<std::endl;
            return 0;
        }
        {
            Window home;
            auto number=home.findChild<QSpinBox*>("pageNumber");
            auto total=home.findChild<QLabel*>("pageTotal");
            require(number && total && home.findChild<QToolBar*>("mainToolbar")->isHidden(),"empty home hides toolbar");
            const auto emptySize=number->parentWidget()->sizeHint();
            PdfDocument sample; require(sample.createSample(3),"page indicator sample");
            const auto path=directory.filePath("page-indicator.pdf");
            require(sample.saveCopy(path),"save page indicator sample");
            for(int pass=0;pass<2;++pass) {
                home.openDocument(path);
                require(!home.findChild<QToolBar*>("mainToolbar")->isHidden() && number->isEnabled() && number->text()=="1" && total->text().trimmed()=="/ 3","restore toolbar and page indicator on open");
                require(number->parentWidget()->sizeHint()==emptySize,"page indicator keeps layout space");
                number->setValue(2);
                require(number->text()=="2","page navigation remains editable");
                number->setValue(1);
                home.findChild<QAction*>("closeDocumentAction")->trigger();
                require(home.findChild<QToolBar*>("mainToolbar")->isHidden(),"hide toolbar after closing last file");
                require(number->parentWidget()->sizeHint()==emptySize,"empty indicator preserves layout after close");
            }
        }
        Window window;
        auto updateCheck=window.findChild<QAction*>("checkUpdatesAction");
        auto automaticUpdates=window.findChild<QAction*>("automaticUpdatesAction");
        require(updateCheck && automaticUpdates && automaticUpdates->isChecked(),"update menu and automatic checks enabled by default");
        automaticUpdates->trigger();
        { QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
          require(!settings.value("updates/automatic",true).toBool(),"automatic update preference persisted"); }
        automaticUpdates->trigger();
        window.show();
        {
            auto tools=window.findChild<QToolBar*>("editingTools");
            auto eraser=window.findChild<QAction*>("editTool4");
            auto pen=window.findChild<QAction*>("editTool3");
            auto highlight=window.findChild<QAction*>("highlightAction");
            const auto actions=tools->actions();
            require(actions.indexOf(eraser)==actions.indexOf(pen)+1 && actions.indexOf(highlight)==actions.indexOf(eraser)+1,"eraser button between pen and highlight");
            require(eraser->shortcut()==QKeySequence(Qt::Key_F5) && eraser->toolTip().contains("F5"),"eraser F5 shortcut and tooltip");
            auto penButton=qobject_cast<QToolButton*>(tools->widgetForAction(pen));
            require(penButton && penButton->menu() && !penButton->menu()->actions().contains(eraser),"eraser removed from pen dropdown");
            require(!eraser->icon().pixmap(24,24).isNull() && !eraser->icon().pixmap(96,96).isNull(),"eraser vector icon renders at multiple sizes");
        }

        for(auto button:window.findChildren<QPushButton*>()) require(button->text()!="Aplicar a la anotación seleccionada","drawing menus omit apply-to-selected action");
        require(window.findChild<QSpinBox*>("highlightOpacity")->value()==80,"default highlight opacity is eighty percent");
        {
            QDialog nativeContainer(&window);
            nativeContainer.setAttribute(Qt::WA_DontShowOnScreen);
            QShowEvent show;
            QApplication::sendEvent(&nativeContainer,&show);
            require(nativeContainer.internalWinId()==0,"theme handling leaves invisible native-dialog containers unmaterialized");
        }
        auto searchPanelControls=window.findChild<QWidget*>("searchPanel");
        for(auto button:searchPanelControls->findChildren<QPushButton*>()) require(button->text()!="×","search panel omits close button");
        auto annotationsPanel=window.findChild<QWidget*>("annotationsPanel");
        auto annotationsLayout=qobject_cast<QVBoxLayout*>(annotationsPanel->layout());
        require(annotationsLayout->itemAt(annotationsLayout->count()-1)->widget()==window.findChild<QPushButton*>("exportFromAnnotations"),"export annotations is the bottom panel control");
        require(annotationsPanel->findChildren<QPushButton*>().size()==1,"annotation panel has no editing button row");
        auto iconToolbar=window.findChild<QToolBar*>("editingTools");
        for(int tool=0;tool<5;++tool) {
            auto action=window.findChild<QAction*>(tool<4 ? QString("editTool%1").arg(tool) : QString("highlightAction"));
            auto button=qobject_cast<QToolButton*>(iconToolbar->widgetForAction(action));
            require(button && button->toolButtonStyle()==Qt::ToolButtonIconOnly && !action->icon().isNull(),"editing tools show vector icons without labels");
            require(button->accessibleName()==action->text() && button->toolTip().contains(action->text()) && button->toolTip().contains(action->shortcut().toString(QKeySequence::NativeText)),"icon buttons retain accessible names and shortcut tooltips");
            if(tool>=3) require(button->menu() && button->popupMode()==QToolButton::MenuButtonPopup,"pencil and highlight retain dropdowns");
        }
        auto checkToolIcons=[&](bool dark) {
            for(const auto& name:{"editTool0","editTool1","editTool2","editTool3","highlightAction"}) {
                auto image=window.findChild<QAction*>(name)->icon().pixmap(24,24).toImage(); int readable=0;
                require(image.pixelColor(0,0).alpha()==0 && image.pixelColor(image.width()-1,0).alpha()==0,"vector icons have transparent backgrounds");
                for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x) { auto color=image.pixelColor(x,y); if(color.alpha()>100 && (dark ? color.lightness()>150 : color.lightness()<100)) ++readable; }
                require(readable>30,"vector tool icons follow theme contrast");
            }
        };
        checkToolIcons(false);
        app.processEvents();
        for(const auto& name:{"editTool3","highlightAction","underlineAction"}) {
            auto button=qobject_cast<QToolButton*>(iconToolbar->widgetForAction(window.findChild<QAction*>(name)));
            require(button && button->menu(),"drawing settings dropdown exists");
            auto expected=button->mapToGlobal(QPoint(0,button->height()));
            // Deliberately request an upward position to exercise the override.
            button->menu()->popup(expected-QPoint(0,400)); app.processEvents();
            require(button->menu()->isVisible() && button->menu()->pos().y()==expected.y(),"pencil highlight and underline menus always open below their buttons");
            if(!output.isEmpty()) button->menu()->grab().save(output+"/downward-"+QString(name)+".png");
            for(auto combo:button->menu()->findChildren<QComboBox*>()) {
                const int originalColor=combo->currentIndex();
                for(int selected:{0,combo->count()-1}) {
                    combo->setCurrentIndex(selected); combo->showPopup(); app.processEvents();
                    require(combo->view()->window()->isVisible() && combo->view()->window()->pos().y()==combo->mapToGlobal(QPoint(0,combo->height())).y(),"color choices open below the field regardless of selected color");
                    combo->hidePopup();
                }
                combo->setCurrentIndex(originalColor);
            }
            button->menu()->hide();
        }
        require(window.findChild<QAction*>("saveFileAction")->shortcut()==QKeySequence("Ctrl+G") && window.findChild<QAction*>("saveAsFileAction")->shortcut()==QKeySequence("Ctrl+Shift+G") && window.findChild<QAction*>("goPage")->shortcut()==QKeySequence("Ctrl+I"),"requested shortcuts migrate saved legacy assignments without conflicts");
        auto toolbarHost=window.findChild<QWidget*>("toolbarHost");
        require(toolbarHost,"toolbar available");
        for(auto button:toolbarHost->findChildren<QToolButton*>())
            require(button->text()!="Inicio","Inicio removed from toolbar");
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") {
            auto native=GetMenu(reinterpret_cast<HWND>(window.winId()));
            require(native && GetMenuItemCount(native)==7,"native menus include Workbench and Help as last menu");
            for(int index:{0,1,2,3}) {
                MENUINFO info{};
                info.cbSize=sizeof(info);
                info.fMask=MIM_STYLE;
                auto popup=GetSubMenu(native,index);
                require(GetMenuInfo(popup,&info) && !(info.dwStyle & MNS_NOCHECK) &&
                        !(GetMenuState(popup,0,MF_BYPOSITION)&MF_OWNERDRAW),
                        "light menus retain the Win32 margin and native drawing");
            }
            require(!GetSubMenu(native,5),"Workbench opens directly without a dropdown");
            wchar_t helpTitle[32]{}; GetMenuStringW(native,6,helpTitle,32,MF_BYPOSITION);
            require(QString::fromWCharArray(helpTitle)=="A&yuda","Help is the last native menu and uses Alt+Y");
            auto popup=GetSubMenu(native,0);
            require(popup && GetMenuItemCount(popup)==14,"native file menu sections available");
        }
#endif
        {
            bool aboutShown=false;
            QTimer::singleShot(0,[&]{ auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget()); if(!dialog) return;
                auto text=dialog->findChild<QLabel*>("aboutGpdfText");
                aboutShown=dialog->objectName()=="aboutGpdfDialog" && text && text->text()==QString("Grant's PDF Reader versión %1\nCreado por Lautaro Grant").arg(GPDF_VERSION) && text->alignment()==Qt::AlignCenter;
                if(!output.isEmpty()) dialog->grab().save(output+"/about-gpdf.png"); dialog->accept();
            });
            auto action=window.findChild<QAction*>("aboutGpdfAction"); require(action,"About GPDF action exists");
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") SendMessageW(reinterpret_cast<HWND>(window.winId()),WM_COMMAND,action->property("nativeCommand").toUInt(),0);
            else
#endif
                action->trigger();
            require(aboutShown,"About dialog opens with centered name version and author");
        }
        {
            QDialogButtonBox translated(QDialogButtonBox::Save|QDialogButtonBox::Cancel|QDialogButtonBox::RestoreDefaults);
            require(translated.button(QDialogButtonBox::Save)->text().remove('&')=="Guardar" && translated.button(QDialogButtonBox::Cancel)->text().remove('&')=="Cancelar","standard Qt buttons translated into Spanish");
            QKeySequenceEdit shortcut; require(shortcut.findChild<QLineEdit*>()->placeholderText()=="Presionar un atajo","shortcut placeholder translated into neutral Spanish");
        }
        for(const QByteArray& content : QList<QByteArray>{
            "BT /F1 20 Tf 200 600 Td (Cropped selection alignment) Tj 0 -40 Td (Second line stays separate) Tj ET\n",
            "BT /F1 1 Tf 20 0 0 20 200 600 Tm (Cropped selection alignment) Tj 0 -2 Td (Second line stays separate) Tj ET\n",
            "q 20 0 0 20 0 0 cm BT /F1 1 Tf 10 30 Td (Cropped selection alignment) Tj 0 -2 Td (Second line stays separate) Tj ET Q\n",
            "BT /F1 100 Tf .2 0 0 .2 200 600 Tm (Cropped selection alignment) Tj 0 -200 Td (Second line stays separate) Tj ET\n",
            "BT /F1 1 Tf 0 20 -20 0 200 300 Tm (Cropped selection alignment) Tj 0 -2 Td (Second line stays separate) Tj ET\n"}) {
            // Font, text matrix and page matrix scales must give identical selections.
            QList<QByteArray> objects={"<< /Type /Catalog /Pages 2 0 R >>","<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /CropBox [100 200 500 750] /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /CropBox [100 200 500 750] /Rotate 90 /Resources << /Font << /F1 5 0 R >> >> /Contents 6 0 R >>",
                "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>","<< /Length "+QByteArray::number(content.size())+" >>\nstream\n"+content+"endstream"};
            QByteArray data="%PDF-1.4\n"; QList<int> offsets;
            for(int i=0;i<objects.size();++i) { offsets.append(data.size()); data+=QByteArray::number(i+1)+" 0 obj\n"+objects[i]+"\nendobj\n"; }
            int xref=data.size(); data+="xref\n0 7\n0000000000 65535 f \n";
            for(int offset:offsets) data+=QByteArray::number(offset).rightJustified(10,'0')+" 00000 n \n";
            data+="trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n"+QByteArray::number(xref)+"\n%%EOF\n";
            QFile croppedFile(directory.path()+"/cropped.pdf"); require(croppedFile.open(QIODevice::WriteOnly) && croppedFile.write(data)==data.size(),"write cropped fixture"); croppedFile.close();
            PdfDocument cropped; require(cropped.open(croppedFile.fileName()),"open cropped fixture");
            auto origin=cropped.normalizedToPage(0,{0,0}); require(QLineF(origin,{100,750}).length()<0.002,"cropped visible origin includes CropBox offset");
            PageView canvas(cropped); canvas.newDocument(); canvas.setViewportSize({800,850});
            for(int page=0;page<2;++page) {
                require(cropped.setPage(page),"activate cropped or intrinsically rotated page");
                auto match=cropped.searchPage(page,"Cropped"); require(match.size()==1,"cropped text found");
                auto pdfCenter=match.first().rectangles.first().center();
                for(int turn=0;turn<4;++turn) {
                    canvas.setRotation(turn);
                    auto device=canvas.devicePoint(pdfCenter); auto back=canvas.pdfPoint(device);
                    require(QLineF(pdfCenter,back).length()<0.003 && cropped.characterAt(back)>=match.first().first,"cropped selection point follows rendering and both rotations");
                    QMouseEvent doubleClick(QEvent::MouseButtonDblClick,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                    QApplication::sendEvent(&canvas,&doubleClick);
                    require(cropped.selectionText(canvas.first,canvas.last)=="Cropped","double click selects whole word with crop and rotation");
                    QMouseEvent releaseClick(QEvent::MouseButtonRelease,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                    QApplication::sendEvent(&canvas,&releaseClick);
                    QMouseEvent thirdClick(QEvent::MouseButtonPress,device,canvas.mapToGlobal(device.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                    QApplication::sendEvent(&canvas,&thirdClick); QApplication::sendEvent(&canvas,&releaseClick);
                    require(cropped.selectionText(canvas.first,canvas.last)=="Cropped selection alignment","triple click selects only the visual line with crop and rotation");
                }
                auto image=cropped.render(1); auto normalized=cropped.pageToNormalized(page,pdfCenter);
                auto rect=match.first().rectangles.first(); auto a=cropped.pageToNormalized(page,rect.topLeft()),b=cropped.pageToNormalized(page,rect.bottomRight());
                QRect pixels(QPoint(int(a.x()*image.width()),int(a.y()*image.height())),QPoint(int(b.x()*image.width()),int(b.y()*image.height()))); pixels=pixels.normalized().intersected(image.rect()); int dark=0;
                for(int y=pixels.top();y<=pixels.bottom();++y) for(int x=pixels.left();x<=pixels.right();++x) if(image.pixelColor(x,y).lightness()<100) ++dark;
                require(dark>50 && normalized.x()>0 && normalized.y()>0,"cropped selection rectangle covers rendered glyphs");
            }
        }
        window.loadPath(fixture);
        app.processEvents();
        auto list=window.findChild<QListWidget*>("annotationList");
        auto scope=window.findChild<QComboBox*>("annotationScope");
        require(scope && scope->currentIndex()==0,"document annotations are default");
        require(list && list->count()==2 && list->item(0)->text().contains("Página 1"),"document entries include page number");
        scope->setCurrentIndex(1);
        PageView* view=nullptr;
        for(auto widget:window.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) { view=page; break; }
        auto edit=window.findChild<QAction*>("editSelectedAnnotationAction");
        auto remove=window.findChild<QAction*>("deleteSelectionAction");
        require(list && view && edit && remove,"UI controls available");
        for(int tool=0;tool<5;++tool) {
            QKeyEvent key(QEvent::KeyPress,Qt::Key_F1+tool,Qt::NoModifier); QApplication::sendEvent(view,&key);
            require(view->tool==PageView::Tool(tool) && window.findChild<QAction*>(QString("editTool%1").arg(tool))->isChecked(),"function keys select editing tools and preserve active indication");
        }
        QKeyEvent selectTool(QEvent::KeyPress,Qt::Key_F1,Qt::NoModifier); QApplication::sendEvent(view,&selectTool);
        bool pageShortcutOpened=false;
        QTimer::singleShot(0,[&]{ if(auto input=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { pageShortcutOpened=true; input->setIntValue(view->pdf.pageIndex()+1); input->accept(); } });
        QKeyEvent pageKey(QEvent::KeyPress,Qt::Key_I,Qt::ControlModifier); QApplication::sendEvent(view,&pageKey); require(pageShortcutOpened,"Ctrl I opens go-to-page dialog");
        auto zoomPercent=window.findChild<QSpinBox*>("zoomPercent");
        require(zoomPercent && zoomPercent->value()==125,"zoom percentage reflects initial scale");
        zoomPercent->setValue(100);
        require(view->scale==1.0,"editable percentage changes document zoom");
        QAction* zoomPlus=nullptr; QAction* zoomMinus=nullptr;
        for(auto a:window.findChildren<QAction*>()) { if(a->text()=="+") zoomPlus=a; if(a->text()=="−") zoomMinus=a; }
        require(zoomPlus && zoomMinus,"zoom buttons available");
        zoomPlus->trigger(); require(zoomPercent->value()==110 && qFuzzyCompare(view->scale,1.10),"toolbar plus advances ten percentage points");
        zoomMinus->trigger(); require(zoomPercent->value()==100 && view->scale==1.0,"toolbar minus decreases ten percentage points");
        zoomPercent->setValue(10); zoomMinus->trigger(); require(view->scale==0.10 && zoomPercent->value()==10,"zoom lower limit");
        zoomPercent->setValue(500); zoomPlus->trigger(); require(view->scale==5.0 && zoomPercent->value()==500,"zoom upper limit");
        zoomPercent->setValue(125);
        auto mode=window.findChild<QComboBox*>("viewMode");
        require(mode && mode->itemText(0)=="Vista continua","continuous view label");
        for(int index=0;index<3;++index) {
            mode->setCurrentIndex(index); mode->showPopup(); app.processEvents();
            require(mode->view()->window()->pos().y()>=mode->mapToGlobal(QPoint(0,mode->height())).y(),"view popup opens below selector");
            mode->hidePopup();
        }
        mode->setCurrentIndex(0);
        auto scroll=window.findChild<QScrollArea*>();
        auto toggle=window.findChild<QAction*>("toggleAnnotations");
        auto panel=window.findChild<QWidget*>("annotationsPanel");
        require(toggle && panel && !toggle->isChecked() && panel->isHidden(),"annotations hidden on open");
        require(window.windowTitle().contains("ui.pdf"),"title shows file name");
        toggle->trigger(); app.processEvents();
        require(!panel->isHidden(),"annotations can be shown");
        auto snapshot=[&](QString name){ for(int pass=0;pass<4;++pass) { app.processEvents(); view->workers.waitForDone(); } if(!output.isEmpty()) { require(window.grab().save(output+"/"+name+".png"),"save view screenshot"); } };
        require(mode && scroll && mode->currentIndex()==0 && view->mode==PageView::Continuous,"continuous is default");
        require(view->pageRects.size()==5 && view->pageRects[4].top()>view->pageRects[3].bottom(),"continuous includes all pages with spacing");
        auto find=window.findChild<QAction*>("focusSearch");
        auto searchPanel=window.findChild<QWidget*>("searchPanel");
        auto searchInput=window.findChild<QLineEdit*>("searchInput");
        auto results=window.findChild<QListWidget*>("searchResults");
        auto searchToggle=window.findChild<QAction*>("searchAction");
        require(find && searchPanel && searchInput && results && searchToggle,"search UI available");
        require(window.findChild<QLabel*>("searchStatus")->text().isEmpty(),"empty search starts with no status message");
        find->trigger();
        require(!searchPanel->isHidden(),"find opens left panel");
        searchInput->setText("SELECT");
        QMetaObject::invokeMethod(searchInput,"returnPressed");
        QElapsedTimer timeout; timeout.start();
        while(results->count()<5 && timeout.elapsed()<2000) app.processEvents(QEventLoop::AllEvents,20);
        require(results->count()==5,"all document pages searched case-insensitively");
        results->setCurrentRow(4);
        require(view->pdf.pageIndex()==4 && view->searchPage==4 && !view->searchRects.isEmpty(),"search result navigates and marks text");
        mode->setCurrentIndex(1); results->setCurrentRow(2);
        require(view->pdf.pageIndex()==2 && !view->pageRects[2].isEmpty() && view->searchPage==2,"result navigation in single mode");
        mode->setCurrentIndex(2); results->setCurrentRow(1);
        require(view->pdf.pageIndex()==1 && !view->pageRects[0].isEmpty() && !view->pageRects[1].isEmpty(),"result navigation in double mode");
        window.activateWindow(); app.processEvents(); results->setFocus(); app.processEvents();
        require(results->hasFocus(),"search result keyboard fixture has focus");
        QKeyEvent nextResult(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier); QApplication::sendEvent(results,&nextResult);
        require(results->currentRow()==2 && view->pdf.pageIndex()==2,"Enter on a search result advances to the next match");
        results->setCurrentRow(4); QApplication::sendEvent(results,&nextResult);
        require(results->currentRow()==0 && view->pdf.pageIndex()==0,"Enter on final search result wraps to the first match");
        snapshot("search-results");
        searchToggle->setChecked(false);
        mode->setCurrentIndex(0);
        scroll->verticalScrollBar()->setValue(0); app.processEvents();
        scroll->verticalScrollBar()->setValue(650); snapshot("continuous-view");
        scroll->verticalScrollBar()->setValue(int(view->pageRects[1].top()));
        timeout.restart();
        while((view->pdf.pageIndex()!=1 || list->count()!=0) && timeout.elapsed()<2000)
            app.processEvents(QEventLoop::AllEvents,20);
        require(view->pdf.pageIndex()==1 && list->count()==0,"scroll activates page and its annotations");
        // Place a note on page two through the canvas, not through the document API.
        view->tool=PageView::Note;
        auto notePoint=view->devicePoint({70,680});
        QTimer::singleShot(0,[]{ if(auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { dialog->setTextValue("Nota de página dos"); dialog->accept(); } });
        QMouseEvent press(QEvent::MouseButtonPress,notePoint,notePoint,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&press);
        require(view->pdf.pageIndex()==1 && list->count()==1 && list->item(0)->text().contains("Nota de página dos"),"continuous annotation belongs to clicked page");
        require(view->commentVisible() && view->findChild<QTextEdit*>("commentContents")->toPlainText()=="Nota de página dos","new comment opens its contents on the page");
        mode->setCurrentIndex(1);
        require(view->pageRects[0].isEmpty() && !view->pageRects[1].isEmpty() && view->pageRects[2].isEmpty(),"single mode shows only current page");
        snapshot("single-view");
        mode->setCurrentIndex(2);
        app.processEvents();
        require(!view->pageRects[0].isEmpty() && !view->pageRects[1].isEmpty() && view->pageRects[2].isEmpty(),"double mode shows current pair");
        require(view->pageRects[0].right()<view->pageRects[1].left() && view->width()<=scroll->viewport()->width(),"two pages fit side by side");
        snapshot("double-view");
        QAction* next=nullptr; QAction* previous=nullptr;
        for(auto action:window.findChildren<QAction*>()) { if(action->text()=="›") next=action; if(action->text()=="‹") previous=action; }
        require(next && previous,"navigation actions exist");
        next->trigger();
        require(view->pdf.pageIndex()==2 && !view->pageRects[2].isEmpty() && !view->pageRects[3].isEmpty(),"double navigation advances one pair");
        next->trigger();
        require(view->pdf.pageIndex()==4 && !view->pageRects[4].isEmpty(),"odd last page displayed");
        next->trigger(); require(view->pdf.pageIndex()==4,"next at end stays in range");
        previous->trigger(); previous->trigger();
        mode->setCurrentIndex(1);
        next->trigger(); require(view->pdf.pageIndex()==1,"single navigation advances one page");
        previous->trigger();
        mode->setCurrentIndex(0);
        scroll->verticalScrollBar()->setValue(200);
        window.findChild<QAction*>("goPrevious")->trigger();
        require(view->pdf.pageIndex()==0 && scroll->verticalScrollBar()->value()==int(view->activeRect().top()),
                "left on first page returns to page start");
        require(view->pdf.pageIndex()==0 && list->count()==2,"switching views preserves page annotations");
        view->tool=PageView::Select;
        require(!edit->isEnabled(),"edit disabled without selection");
        list->setCurrentRow(1);
        require(edit->isEnabled() && view->pdf.canEditAnnotation(1) && !view->pdf.canColorAnnotation(1),"text selection enables correct actions");
        require(view->selectedAnnotation==1,"selection marks page annotation");
        QTimer::singleShot(0,[]{ auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget()); if(dialog) { dialog->setTextValue("Texto editado desde interfaz"); dialog->accept(); } });
        edit->trigger();
        require(list->count()==2 && list->item(1)->text().contains("Texto editado desde interfaz"),"dialog updates selected text");
        require(window.windowTitle().contains("*"),"title indicates pending changes");
        QAction* save=nullptr;
        for(auto action:window.findChildren<QAction*>()) if(action->text()=="Guardar") save=action;
        require(save,"save action exists");
        QKeyEvent saveKey(QEvent::KeyPress,Qt::Key_G,Qt::ControlModifier); QApplication::sendEvent(view,&saveKey);
        require(!view->pdf.dirty() && !window.windowTitle().contains("*"),"in-place save clears pending changes");
        QTimer::singleShot(0,[]{ if(auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) dialog->reject(); });
        edit->trigger();
        require(list->count()==2 && list->item(1)->text().contains("Texto editado desde interfaz"),"cancel preserves text");
        remove->trigger();
        require(list->count()==1 && list->currentRow()==0 && list->item(0)->text().contains("Comentario original"),"delete selects remaining neighbor");
        remove->trigger();
        require(list->count()==0 && view->selectedAnnotation==-1 && !edit->isEnabled(),"last deletion clears selection and actions");
        require(view->pdf.saveCopy(directory.path()+"/views.pdf"),"save annotations after view changes");
        require(view->pdf.open(directory.path()+"/views.pdf") && view->pdf.setPage(1),"reopen second page");
        require(view->pdf.annotationCount()==1 && view->pdf.annotationContents(0)=="Nota de página dos","second-page note persists after deleting first-page annotations");
        window.loadPath(fixture);
        require(results->count()==0 && searchInput->text().isEmpty(),"new document clears search results");
        require(panel->isHidden() && !toggle->isChecked(),"opening another PDF hides annotations again");
        require(view->pdf.annotationContents(1)=="Texto editado desde interfaz","in-place save persisted edited text");
        const int beforeInline=view->pdf.annotationCount();
        view->tool=PageView::Text;
        auto inlinePoint=view->devicePoint({60,400});
        QMouseEvent inlineClick(QEvent::MouseButtonPress,inlinePoint,inlinePoint,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&inlineClick);
        auto inlineInput=view->findChild<QTextEdit*>("inlineTextInput");
        auto inlineSize=view->findChild<QSpinBox*>("inlineTextSize");
        require(inlineInput && inlineSize && !QApplication::activeModalWidget(),"text editor opens on page without modal dialog");
        require(inlineInput->placeholderText()=="Escribir aquí…","inline text placeholder omits keyboard instructions");
        require(view->textStyle.family=="Arial" && view->textStyle.color==Qt::black,"Arial and black are defaults");
        auto letterAction=window.findChild<QAction*>("rotateClockwiseAction");
        letterAction->setShortcut(QKeySequence(Qt::Key_R));
        inlineInput->setFocus();
        for(auto modifiers:{Qt::KeyboardModifiers(Qt::NoModifier),Qt::KeyboardModifiers(Qt::ShiftModifier)}) {
            QKeyEvent letter(QEvent::KeyPress,Qt::Key_R,modifiers,modifiers==Qt::NoModifier ? "r" : "R");
            QApplication::sendEvent(inlineInput,&letter);
        }
        require(inlineInput->toPlainText()=="rR" && view->rotation==0 && view->pdf.annotationCount()==beforeInline,"single letter shortcuts preserve actual inline annotation draft");
        letterAction->setShortcut(QKeySequence("Ctrl+R"));
        inlineInput->setPlainText("Texto directo con acentos: acción"); inlineSize->setValue(22);
        for(auto a:view->findChildren<QAction*>()) if(a->text()=="Azul") a->trigger();
        save->trigger();
        require(view->pdf.annotationCount()==beforeInline+1 && !view->pdf.dirty(),"save commits pending inline text");
        require(view->textStyle.size==22 && view->textStyle.color==QColor("#0078d4"),"inline size and color selected");
        auto savedInline=view->pdf.render(1.0);
        view->beginText({60,300}); view->cancelText();
        require(view->pdf.annotationCount()==beforeInline+1,"discard does not create annotation");
        window.loadPath(fixture);
        require(view->pdf.render(1.0)==savedInline,"inline text persists when reopened");
        view->beginText({60,300});
        auto direct=view->findChildren<QTextEdit*>("inlineTextInput");
        QTextEdit* activeInput=nullptr;
        for(auto input:direct) if(input->isVisible()) activeInput=input;
        require(activeInput && activeInput->styleSheet().contains("background: transparent"),"inline text background transparent");
        activeInput->setPlainText("Confirmado al hacer clic fuera");
        auto outside=view->devicePoint({450,500});
        QMouseEvent outsideClick(QEvent::MouseButtonPress,outside,outside,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&outsideClick);
        require(view->pdf.annotationCount()==beforeInline+2,"outside click commits text once");
        for(auto editor:view->findChildren<QWidget*>("inlineTextEditor")) require(!editor->isVisible(),"outside click does not create another editor");
        view->beginText({60,250});
        QApplication::sendEvent(view,&outsideClick);
        require(view->pdf.annotationCount()==beforeInline+2,"empty editor discarded on outside click");
        for(auto editor:view->findChildren<QWidget*>("inlineTextEditor")) require(!editor->isVisible(),"empty editor closes without replacement");
        auto center=window.findChild<QToolBar*>("centerTools");
        auto editing=window.findChild<QToolBar*>("editingTools");
        require(center && editing && editing->actions().size()==7,"seven annotation tools including eraser and underline in left group");
        require(center->widgetForAction(center->actions()[0])==mode,"view comes first in center group");
        require(center->actions()[2]->text()=="‹" && center->actions()[4]->text()=="›" && center->actions()[6]->text()=="−","pages precede zoom in center group");
        require(view->finishText(),"close pending editor");
        const int existingCount=view->pdf.annotationCount();
        auto textRect=view->pdf.annotationRect(existingCount-1);
        auto hitPoint=view->devicePoint(textRect.center());
        QMouseEvent editClick(QEvent::MouseButtonPress,hitPoint,hitPoint,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        view->tool=PageView::Text;
        QApplication::sendEvent(view,&editClick);
        QTextEdit* reopened=nullptr;
        for(auto input:view->findChildren<QTextEdit*>("inlineTextInput")) if(input->isVisible()) reopened=input;
        require(reopened && reopened->toPlainText()=="Confirmado al hacer clic fuera","Text tool reopens existing annotation");
        auto box=reopened->parentWidget();
        auto family=box->findChild<QFontComboBox*>("inlineTextFont");
        require(family,"inline font chooser available"); family->setCurrentFont(QFont("Segoe UI"));
        TextResizeGrip* grip=nullptr;
        for(auto widget:box->findChildren<QWidget*>()) if(auto candidate=dynamic_cast<TextResizeGrip*>(widget)) grip=candidate;
        require(grip,"resize handle available");
        QPointF gripPosition(8,8),globalGrip=grip->mapToGlobal(QPoint(8,8));
        QMouseEvent gripPress(QEvent::MouseButtonPress,gripPosition,globalGrip,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(grip,&gripPress);
        QMouseEvent gripMove(QEvent::MouseMove,gripPosition+QPointF(40,30),globalGrip+QPointF(40,30),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(grip,&gripMove); app.processEvents();
        reopened->setPlainText("Texto reeditado");
        require(view->finishText() && view->pdf.annotationCount()==existingCount,"editing updates without duplicate annotation");
        require(view->pdf.annotationTextStyle(existingCount-1).family=="Segoe UI","changed font retained");
        auto editedRect=view->pdf.annotationRect(existingCount-1);
        require(editedRect.width()>textRect.width(),"expanded annotation width stored");
        hitPoint=view->devicePoint(editedRect.center());
        QMouseEvent selectClick(QEvent::MouseButtonPress,hitPoint,hitPoint,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        view->tool=PageView::Select; QApplication::sendEvent(view,&selectClick);
        require(view->selectedAnnotation==existingCount-1,"Select tool selects text annotation");
        QMouseEvent doubleClick(QEvent::MouseButtonDblClick,hitPoint,hitPoint,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&doubleClick);
        bool editorShown=false;
        for(auto editor:view->findChildren<QWidget*>("inlineTextEditor")) editorShown|=editor->isVisible();
        require(editorShown && view->tool==PageView::Select,"double click edits while preserving Select tool");
        view->cancelText();
        for(int index=0;index<3;++index) {
            mode->setCurrentIndex(index); previous->trigger(); previous->trigger(); previous->trigger();
            QKeyEvent rightKey(QEvent::KeyPress,Qt::Key_Right,Qt::NoModifier);
            QApplication::sendEvent(view,&rightKey);
            require(view->pdf.pageIndex()==(index==2 ? 2 : 1),"right arrow navigates in each view");
            QKeyEvent leftKey(QEvent::KeyPress,Qt::Key_Left,Qt::NoModifier);
            QApplication::sendEvent(view,&leftKey);
            require(view->pdf.pageIndex()==0,"left arrow navigates in each view");
        }
        require(window.findChild<QTimer*>("searchDebounce")->interval()==600,"automatic search waits 0.6 seconds");
        // Document-wide annotation discovery is deferred while the panel is hidden.
        window.findChild<QAction*>("toggleAnnotations")->setChecked(true);
        scope->setCurrentIndex(0);
        int noteOnSecond=-1;
        for(int row=0;row<list->count();++row) {
            auto item=list->item(row);
            require(item->text().contains(QString("Página %1").arg(item->data(Qt::UserRole).toInt()+1)),"all annotation entries show page");
            if(item->data(Qt::UserRole).toInt()==1) noteOnSecond=row;
        }
        require(noteOnSecond>=0,"global list contains second-page annotation");
        QPersistentModelIndex retainedAnnotation(list->model()->index(noteOnSecond,0));
        list->setCurrentRow(noteOnSecond);
        require(view->pdf.pageIndex()==1 && view->selectedAnnotation==0,"global annotation selection navigates to correct page");
        require(retainedAnnotation.isValid(),"navigation retains unchanged document annotation rows");
        int totalAnnotations=list->count(); remove->trigger();
        require(view->pdf.annotationCount()==0 && list->count()==totalAnnotations-1,"global deletion affects correct page");
        view->setFocus(); auto undoAction=window.findChild<QAction*>("undoAction"); auto redoAction=window.findChild<QAction*>("redoAction");
        require(undoAction && redoAction,"history menu actions available");
        undoAction->trigger(); require(view->pdf.annotationCount()==1 && list->count()==totalAnnotations,"menu undo restores annotation");
        redoAction->trigger(); require(view->pdf.annotationCount()==0,"menu redo repeats deletion");
        mode->setCurrentIndex(1); previous->trigger();
        int movable=view->pdf.annotationCount()-1;
        auto moveRect=view->pdf.annotationRect(movable); auto moveStart=view->devicePoint(moveRect.center());
        view->tool=PageView::Select;
        QMouseEvent movePress(QEvent::MouseButtonPress,moveStart,moveStart,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&movePress);
        QMouseEvent moveMotion(QEvent::MouseMove,moveStart+QPointF(30,20),moveStart+QPointF(30,20),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&moveMotion);
        QMouseEvent moveRelease(QEvent::MouseButtonRelease,moveStart+QPointF(30,20),moveStart+QPointF(30,20),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(view,&moveRelease);
        require(view->pdf.annotationRect(movable).left()>moveRect.left(),"Select tool drags existing text");
        view->setFocus(); window.findChild<QAction*>("copyAction")->trigger();
        int countBeforePaste=view->pdf.annotationCount();
        window.findChild<QAction*>("pasteAnnotationAction")->trigger();
        require(view->pdf.annotationCount()==countBeforePaste+1,"native menu copy and paste annotation work");
        window.findChild<QAction*>("selectPageTextAction")->trigger();
        window.findChild<QAction*>("copyPlainAction")->trigger();
        require(QApplication::clipboard()->text().contains("Page 1") && !QApplication::clipboard()->text().contains('\n'),"copy page text without line breaks");
        window.findChild<QAction*>("selectAllAction")->trigger(); window.findChild<QAction*>("copyAction")->trigger();
        require(QApplication::clipboard()->text().contains("Page 5"),"select all copies document text");
        require(!window.findChild<QAction*>("menuFindAction"),"Edit menu no longer has Search");
        auto menuView=window.findChild<QMenu*>("viewMenu");
        auto menuItems=menuView->actions(); int toolbarIndex=menuItems.indexOf(window.findChild<QAction*>("toggleToolbarAction"));
        const QStringList panelNames={"Búsqueda","Anotaciones","Miniaturas","Marcadores del PDF","Marcadores personales"};
        require(menuItems[toolbarIndex+1]->isSeparator(),"View panel section follows toolbar section");
        for(int i=0;i<panelNames.size();++i) require(menuItems[toolbarIndex+2+i]->text()==panelNames[i],"View panels are in requested order");
        require(menuItems[toolbarIndex+7]->isSeparator() && menuItems[toolbarIndex+8]->text()=="Modo oscuro" && menuItems[toolbarIndex+9]->objectName()=="professionalModeAction" && menuItems[toolbarIndex+10]->text()=="Pantalla completa" && menuItems.size()==toolbarIndex+11,"View ends with dark, professional and fullscreen modes");
        {
            auto professional=window.findChild<QAction*>("professionalModeAction");
            professional->trigger();
            {
                Window restored;
                require(restored.findChild<QAction*>("professionalModeAction")->isChecked(),"professional mode restored in a new window");
                require(!restored.findChild<QAction*>("toggleToolbarAction")->isEnabled(),"restored professional mode disables toolbar toggle");
            }
            require(view->finishText(),"finish edits before testing idle professional mode");
            view->hideComment();
            view->resetSelection();
            view->setFocus();
            QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);
            QKeyEvent repeatedEscape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier,QString(),true);
            QApplication::sendEvent(view,&escape);
            auto exitHint=window.findChild<QLabel*>("professionalExitHint");
            require(professional->isChecked() && exitHint,"idle Escape starts the professional exit confirmation");
            require(!exitHint->isHidden() && exitHint->x()<20 && exitHint->height()>0,
                    "first Escape shows the professional exit hint at the lower left");
            auto opacity=qobject_cast<QGraphicsOpacityEffect*>(exitHint->graphicsEffect());
            require(opacity && opacity->opacity()==0,"professional exit hint starts transparent");
            auto waitForHint=[](int duration) {
                QEventLoop loop;
                QTimer::singleShot(duration,Qt::PreciseTimer,&loop,&QEventLoop::quit);
                loop.exec();
            };
            waitForHint(250);
            require(opacity->opacity()==1,"professional exit hint fades in");
            QApplication::sendEvent(view,&repeatedEscape);
            require(professional->isChecked(),"holding Escape does not exit professional mode");
            waitForHint(2000);
            require(professional->isChecked() && exitHint->isHidden() && opacity->opacity()==0,"expired exit confirmation fades out");
            QApplication::sendEvent(view,&escape);
            waitForHint(250);
            QApplication::sendEvent(view,&escape);
            require(!professional->isChecked() && !exitHint->isHidden(),"second Escape exits immediately and starts fading the hint");
            waitForHint(250);
            require(exitHint->isHidden() && opacity->opacity()==0,"exit hint disappears after fading out");
            Window restored;
            require(!restored.findChild<QAction*>("professionalModeAction")->isChecked(),"disabled professional mode restored in a new window");
            require(restored.findChild<QToolBar*>("mainToolbar")->isHidden(),"empty normal window keeps toolbar hidden");
        }
        window.findChild<QAction*>("searchAction")->setChecked(false); find->trigger(); require(!searchPanel->isHidden(),"View Search opens panel");
        find->trigger(); require(searchPanel->isHidden(),"Ctrl F closes open search panel");
        find->trigger(); require(!searchPanel->isHidden(),"Ctrl F reopens closed search panel");
        auto typeFilter=window.findChild<QComboBox*>("annotationTypeFilter");
        require(typeFilter && typeFilter->currentIndex()==0 && typeFilter->itemText(0)=="Predeterminado","default annotation type filter");
        const int visibleDefault=list->count();
        view->first=0; view->last=4;
        require(view->pdf.highlight(0,4) && view->pdf.ink({{60,180},{110,160},{150,180}}),"add hidden annotation types");
        scope->setCurrentIndex(1); scope->setCurrentIndex(0);
        require(list->count()==visibleDefault,"default filter hides highlight and ink");
        typeFilter->setCurrentIndex(1); require(list->count()==visibleDefault+2,"all annotations includes highlights and ink");
        typeFilter->setCurrentIndex(4); require(list->count()==1 && list->item(0)->text().contains("Lápiz"),"ink-only filter");
        typeFilter->setCurrentIndex(5); require(list->count()==1 && list->item(0)->text().contains("Resaltado"),"highlight-only filter");
        typeFilter->setCurrentIndex(3);
        for(int row=0;row<list->count();++row) require(list->item(row)->text().contains("Texto"),"text-only filter");
        typeFilter->setCurrentIndex(2);
        for(int row=0;row<list->count();++row) require(list->item(row)->text().contains("Comentario"),"comments-only filter");
        typeFilter->setCurrentIndex(0);
        searchToggle->setChecked(false); mode->setCurrentIndex(1); app.processEvents();
        auto fitWidth=window.findChild<QAction*>("fitMode1");
        fitWidth->trigger(); app.processEvents();
        require(view->fit==PageView::Width && view->width()<=scroll->viewport()->width()+2,"fit width adapts document to viewport");
        require(zoomPercent->value()==int(std::lround(view->effectiveScale*100)),"fit updates displayed percentage");
        window.findChild<QAction*>("fitMode2")->trigger(); app.processEvents();
        require(view->fit==PageView::Page && view->height()<=scroll->viewport()->height()+2,"fit page fits document height");
        require(!window.findChild<QAction*>("fitMode3") && !window.findChild<QAction*>("drawingFormatAction"),"removed View menu options");
        for(auto menu:window.findChildren<QMenu*>()) if(menu->title().contains("Editar")) for(auto item:menu->actions()) require(item->objectName()!="editTool4" && item->objectName()!="secondaryHighlightAction","removed Edit menu options");
        window.findChild<QAction*>("viewActualSize")->trigger();
        require(view->fit==PageView::Manual && view->scale==1.0 && zoomPercent->value()==100,"actual size restores 100 percent");
        window.findChild<QAction*>("viewZoomIn")->trigger(); require(view->scale==1.25,"View menu zoom in");
        window.findChild<QAction*>("viewZoomOut")->trigger(); require(view->scale==1.0,"View menu zoom out");
        for(int rotation=0;rotation<4;++rotation) {
            window.findChild<QAction*>(QString("viewRotation%1").arg(rotation))->trigger();
            require(view->rotation==rotation,"orientation menu rotates viewer");
            QPointF original(150,400),mapped=view->pdfPoint(view->devicePoint(original));
            require(QLineF(original,mapped).length()<0.001,"rotation preserves text and annotation coordinates");
            require(view->pageRects[0].width()==(rotation%2 ? 842 : 595),"rotation updates page dimensions");
        }
        window.findChild<QAction*>("viewRotation0")->trigger();
        auto rotate=window.findChild<QAction*>("rotateClockwiseAction");
        view->setFocus();
        auto centerTools=window.findChild<QToolBar*>("centerTools");
        auto rotateButton=qobject_cast<QToolButton*>(centerTools->widgetForAction(rotate));
        require(rotate && rotate->shortcut()==QKeySequence("Ctrl+R") && !rotate->icon().isNull()
                && rotateButton->toolButtonStyle()==Qt::ToolButtonIconOnly,"rotation button and default shortcut");
        for(int turn=1;turn<=4;++turn) {
            QKeyEvent rotateKey(QEvent::KeyPress,Qt::Key_R,Qt::ControlModifier);
            QApplication::sendEvent(view,&rotateKey);
            require(view->rotation==turn%4,"Ctrl R rotates clockwise and wraps at 360 degrees");
        }
        rotate->setShortcut(QKeySequence(Qt::Key_R));
        auto annotationQuery=window.findChild<QLineEdit*>("annotationSearch");
        auto pageEditor=window.findChild<QSpinBox*>("pageNumber")->findChild<QLineEdit*>();
        auto zoomEditor=window.findChild<QSpinBox*>("zoomPercent")->findChild<QLineEdit*>();
        for(QWidget* editor : QList<QWidget*>{searchInput,annotationQuery,pageEditor,zoomEditor}) {
            auto input=qobject_cast<QLineEdit*>(editor);
            auto previousText=input->text();
            editor->setFocus();
            QKeyEvent overrideKey(QEvent::ShortcutOverride,Qt::Key_R,Qt::NoModifier,"r");
            QApplication::sendEvent(editor,&overrideKey);
            require(overrideKey.isAccepted(),"text fields reserve letters from QAction shortcuts");
            QKeyEvent typingKey(QEvent::KeyPress,Qt::Key_R,Qt::NoModifier,"r");
            QApplication::sendEvent(editor,&typingKey);
            require(view->rotation==0,"custom single letter shortcut does not interrupt typing");
            if(editor==searchInput || editor==annotationQuery) require(input->text().contains('r'),"search fields receive assigned shortcut letter");
            if(QApplication::focusWidget()==editor) {
                QKeyEvent bubbledKey(QEvent::KeyPress,Qt::Key_R,Qt::NoModifier,"r");
                QApplication::sendEvent(editor->parentWidget(),&bubbledKey);
                require(view->rotation==0,"editor focus protects keys propagated to parent widgets");
            }
            input->setText(previousText);
        }
        searchInput->clear();
        auto zoomControl=window.findChild<QSpinBox*>("zoomPercent");
        int previousZoom=zoomControl->value(); zoomControl->setValue(100);
        zoomEditor->setFocus();
        QKeyEvent incrementZoom(QEvent::KeyPress,Qt::Key_Up,Qt::NoModifier);
        QApplication::sendEvent(zoomEditor,&incrementZoom);
        require(zoomControl->value()==110 && view->rotation==0,"spin box arrow navigation remains available while letter shortcut is assigned");
        zoomControl->setValue(previousZoom);
        view->setFocus();
        QKeyEvent rotateLetter(QEvent::KeyPress,Qt::Key_R,Qt::NoModifier);
        QApplication::sendEvent(view,&rotateLetter);
        require(view->rotation==1,"custom letter shortcut works in document");
        rotate->setShortcut(QKeySequence("Ctrl+R"));
        window.findChild<QAction*>("viewRotation0")->trigger();
        window.findChild<QAction*>("menuPageMode2")->trigger(); require(view->mode==PageView::Double,"view mode submenu controls toolbar");
        window.findChild<QAction*>("menuPageMode0")->trigger(); require(view->mode==PageView::Continuous,"continuous mode from View menu");
        snapshot("toolbar-inline");
        auto toolbar=window.findChild<QToolBar*>("mainToolbar");
        auto toolbarAction=window.findChild<QAction*>("toggleToolbarAction");
        require(toolbar && toolbarAction && toolbar->contextMenuPolicy()==Qt::PreventContextMenu,"toolbar context menu disabled");
        toolbarAction->trigger(); require(toolbar->isHidden(),"View menu hides toolbar");
        toolbarAction->trigger(); require(!toolbar->isHidden(),"View menu restores toolbar");
        find->trigger(); searchInput->setText("SELECT"); QMetaObject::invokeMethod(searchInput,"returnPressed");
        timeout.restart(); while(results->count()<5 && timeout.elapsed()<2000) app.processEvents(QEventLoop::AllEvents,20);
        require(results->count()==5,"Enter starts a new search immediately");
        require(results->item(0)->data(Qt::UserRole).toString().contains("<b>Página 1</b>") && results->item(0)->data(Qt::UserRole).toString().count("<b>")==2,"search page and matched passage bold");
        results->setCurrentRow(1); QMetaObject::invokeMethod(searchInput,"returnPressed");
        require(view->pdf.pageIndex()==2 && results->currentRow()==2,"Enter advances existing search");
        results->setCurrentRow(4); QMetaObject::invokeMethod(searchInput,"returnPressed");
        require(view->pdf.pageIndex()==0 && results->currentRow()==0,"Enter wraps after last result");
        results->setCurrentRow(1); next->trigger(); QMetaObject::invokeMethod(searchInput,"returnPressed");
        require(view->pdf.pageIndex()==2 && results->currentRow()==2,"Enter follows current document location");
        // Search navigation reserves both shortcut dispatch and key handling, even with conflicting custom bindings.
        auto savedRotationShortcut=rotate->shortcut();
        auto savedSearchShortcut=window.findChild<QAction*>("searchEnterAction")->shortcut();
        window.findChild<QAction*>("searchEnterAction")->setShortcut(QKeySequence("Alt+Return"));
        window.activateWindow(); app.processEvents();
        for(QWidget* target : QList<QWidget*>{searchInput,results}) {
            target->setFocus(); app.processEvents();
            require(QApplication::focusWidget()==target,"search navigation test focuses its intended control");
            for(auto key : {Qt::Key_Down,Qt::Key_Up,Qt::Key_Return,Qt::Key_Enter}) {
                for(auto modifiers : {Qt::NoModifier,Qt::ShiftModifier}) {
                    if((key==Qt::Key_Up || key==Qt::Key_Down) && modifiers!=Qt::NoModifier) continue;
                    results->setCurrentRow(2);
                    const int beforeRotation=view->rotation;
                    rotate->setShortcut(QKeySequence(QKeyCombination(modifiers,key)));
                    QKeyEvent reserve(QEvent::ShortcutOverride,key,modifiers);
                    QApplication::sendEvent(target,&reserve);
                    require(reserve.isAccepted(),"search navigation overrides conflicting customized shortcuts");
                    QKeyEvent navigate(QEvent::KeyPress,key,modifiers);
                    QApplication::sendEvent(target,&navigate);
                    const int expected=(key==Qt::Key_Up || modifiers==Qt::ShiftModifier) ? 1 : 3;
                    if(results->currentRow()!=expected || view->pdf.pageIndex()!=expected) throw std::runtime_error(QString("search navigation: target=%1 key=%2 modifiers=%3 expected=%4 row=%5 page=%6 focus=%7").arg(target->objectName()).arg(int(key)).arg(int(modifiers)).arg(expected).arg(results->currentRow()).arg(view->pdf.pageIndex()).arg(QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : "none").toStdString());
                    require(view->rotation==beforeRotation,"search navigation does not trigger conflicting custom action");
                }
            }
            results->setCurrentRow(0);
            QKeyEvent previousResult(QEvent::KeyPress,Qt::Key_Return,Qt::ShiftModifier);
            QApplication::sendEvent(target,&previousResult);
            require(results->currentRow()==4,"Shift Enter wraps to final search result");
        }
        rotate->setShortcut(savedRotationShortcut);
        window.findChild<QAction*>("searchEnterAction")->setShortcut(savedSearchShortcut);
        for(int i=0;i<mode->count();++i) require(!mode->itemIcon(i).isNull(),"each view mode has an icon");
        require(mode->width()==46 && mode->currentText()==mode->toolTip(),"compact view mode retains descriptive tooltip");
        for(int index:{1,2,0}) {
            mode->setFocus(); mode->setCurrentIndex(index); app.processEvents();
            require(QApplication::focusWidget()==view,"changing view returns keyboard focus to document");
        }
        mode->showPopup(); app.processEvents();
        auto popupViewport=mode->view()->viewport();
        auto choice=mode->view()->visualRect(mode->model()->index(2,0)).center();
        QMouseEvent chooseDown(QEvent::MouseButtonPress,choice,popupViewport->mapToGlobal(choice),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent chooseUp(QEvent::MouseButtonRelease,choice,popupViewport->mapToGlobal(choice),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(popupViewport,&chooseDown); QApplication::sendEvent(popupViewport,&chooseUp); app.processEvents();
        require(mode->currentIndex()==2 && QApplication::focusWidget()==view,"popup view selection restores document focus after popup closes");
        mode->setCurrentIndex(0);
        bool previewRendered=false;
        QTimer::singleShot(100,[&]{
            for(auto widget:QApplication::topLevelWidgets()) if(auto dialog=qobject_cast<QPrintPreviewDialog*>(widget)) {
                auto preview=dialog->findChild<QPrintPreviewWidget*>(); previewRendered=preview && preview->pageCount()==5; dialog->reject();
            }
        });
        window.findChild<QAction*>("printPreviewAction")->trigger();
        require(previewRendered,"print preview renders every page");
        save->trigger();
        auto recent=window.findChild<QAction*>("recentFile0");
        require(recent && recent->isVisible() && recent->isEnabled(),"opened file available in recent menu");
        window.findChild<QAction*>("closeDocumentAction")->trigger();
        require(!view->pdf.loaded() && results->count()==0 && window.windowTitle()=="GPDF","close document restores start screen");
        require(!window.findChild<QAction*>("printAction")->isEnabled(),"print disabled without a document");
        recent->trigger(); require(view->pdf.loaded() && window.windowTitle().contains("ui.pdf"),"recent menu reopens saved document");
        require(results->item(0)==nullptr,"new document clears results");
        auto tabs=window.findChild<QTabBar*>("documentTabs");
        auto tabsToolbar=window.findChild<QToolBar*>("documentToolbar");
        require(tabs && tabs->count()==1 && tabsToolbar->isHidden(),"one document hides document tabs");
        QString second=directory.path()+"/second.pdf";
        { PdfDocument document; require(document.createSample(2),"second fixture"); require(document.saveCopy(second),"save second fixture"); }
        view->pdf.setPage(2); view->refresh();
        require(view->pdf.note({100,650},"Cambio sin guardar"),"first document pending change");
        window.openDocument(second); app.processEvents();
        require(tabs->count()==2 && !tabsToolbar->isHidden() && view->pdf.pageCount()==2,"two documents show tabs");
        const auto hasTabCloseButton=[tabs](int index) {
            return tabs->tabButton(index,QTabBar::LeftSide) || tabs->tabButton(index,QTabBar::RightSide);
        };
        require(!hasTabCloseButton(0) && hasTabCloseButton(1),"inactive tab reserves no close button space");
        require(tabs->isMovable(),"document tabs allow dragging");
        tabs->moveTab(1,0); app.processEvents();
        require(tabs->currentIndex()==0 && view->pdf.pageCount()==2,"moving active tab preserves active PDF");
        tabs->setCurrentIndex(1); app.processEvents();
        require(view->pdf.pageCount()==5 && view->pdf.pageIndex()==2 && view->pdf.dirty(),"reordered tab restores original dirty document");
        require(!hasTabCloseButton(0) && hasTabCloseButton(1),"close button follows tab selection after reordering");
        tabs->moveTab(0,1); app.processEvents();
        require(tabs->currentIndex()==0 && view->pdf.pageCount()==5,"moving inactive tab preserves active PDF");
        window.openDocument(second);
        auto originalTabText=tabs->tabText(1);
        tabs->setTabText(1,QString(180,'W')+".pdf"); app.processEvents();
        require(tabs->tabRect(1).width()<=240 && tabs->elideMode()==Qt::ElideRight,"long document tabs have bounded width and ellipsis");
        require(tabs->tabToolTip(1)==second,"full document path remains in tooltip");
        tabs->setTabText(1,originalTabText);
        require(tabsToolbar->geometry().bottom()<=toolbar->geometry().top(),"tabs appear above tools");
        snapshot("document-tabs");
        window.findChild<QAction*>("toggleAnnotations")->setChecked(true); app.processEvents();
        for(auto name:{"annotationScope","annotationTypeFilter"}) {
            auto combo=window.findChild<QComboBox*>(name);
            combo->showPopup(); app.processEvents();
            require(combo->view()->window()->pos().y()>=combo->mapToGlobal(QPoint(0,combo->height())).y(),"annotation popup opens downwards");
            combo->hidePopup();
        }

        require(view->pdf.freeText({100,650},"Segundo documento"),"second independent change");
        tabs->setCurrentIndex(0); app.processEvents();
        require(view->pdf.pageCount()==5 && view->pdf.pageIndex()==2 && view->pdf.dirty(),"switch restores first page and changes");
        require(view->pdf.annotationContents(view->pdf.annotationCount()-1)=="Cambio sin guardar","first annotations preserved");
        window.openDocument(second); require(tabs->count()==2 && tabs->currentIndex()==1,"opening existing document activates tab");
        require(view->pdf.annotationContents(0)=="Segundo documento" && view->pdf.canUndo(),"second annotations and history preserved");
        QKeyEvent cycle(QEvent::KeyPress,Qt::Key_Tab,Qt::ControlModifier); QApplication::sendEvent(searchInput,&cycle);
        require(tabs->currentIndex()==0,"Ctrl Tab cycles documents from search input");
        QApplication::sendEvent(view,&cycle); require(tabs->currentIndex()==1,"Ctrl Tab wraps documents");
        QKeyEvent backwards(QEvent::KeyPress,Qt::Key_Backtab,Qt::ControlModifier|Qt::ShiftModifier); QApplication::sendEvent(view,&backwards);
        require(tabs->currentIndex()==0,"Ctrl Shift Tab goes backwards");
        QKeyEvent reverseFocus(QEvent::KeyPress,Qt::Key_Backtab,Qt::ShiftModifier); QApplication::sendEvent(view,&reverseFocus);
        require(tabs->currentIndex()==0,"Shift Tab does not switch documents");
        auto autoTimer=window.findChild<QTimer*>("autoScrollTimer");
        auto scrollArea=window.findChild<QScrollArea*>();
        QPoint global=scrollArea->viewport()->mapToGlobal(scrollArea->viewport()->rect().center()),local=view->mapFromGlobal(global);
        QMouseEvent middle(QEvent::MouseButtonPress,local,global,Qt::MiddleButton,Qt::MiddleButton,Qt::NoModifier);
        QApplication::sendEvent(view,&middle);
        require(autoTimer->isActive() && QApplication::overrideCursor(),"middle click starts scrolling cursor");
        auto anchor=window.findChild<QLabel*>("autoScrollAnchor");
        require(!anchor,"autoscroll does not create a fixed indicator on the page");
#ifdef Q_OS_WIN
        require(NativeScrollCursor::handle(NativeScrollCursor::Neutral) && NativeScrollCursor::handle(NativeScrollCursor::Up) && NativeScrollCursor::handle(NativeScrollCursor::Down),"Windows supplies all three native vertical scroll cursors");
        require(QApplication::overrideCursor()->pixmap().cacheKey()==NativeScrollCursor::cursor(NativeScrollCursor::Neutral).pixmap().cacheKey(),"autoscroll starts with native neutral arrows");
        if(!output.isEmpty()) {
            NativeScrollCursor::cursor(NativeScrollCursor::Neutral).pixmap().save(output+"/native-scroll-neutral.png");
            NativeScrollCursor::cursor(NativeScrollCursor::Up).pixmap().save(output+"/native-scroll-up.png");
            NativeScrollCursor::cursor(NativeScrollCursor::Down).pixmap().save(output+"/native-scroll-down.png");
        }
#endif
        auto previousFit=view->fit; double previousScale=view->scale;
        view->setFit(PageView::Manual); view->setZoom(3.0); app.processEvents();
        auto horizontalBar=scrollArea->horizontalScrollBar();
        horizontalBar->setValue(0);
        require(horizontalBar->maximum()>0,"wide PDF enables horizontal autoscroll");
        QCursor::setPos(global+QPoint(150,0)); QMetaObject::invokeMethod(autoTimer,"timeout");
        require(horizontalBar->value()>0,"cursor right of anchor scrolls horizontally");
        QCursor::setPos(global-QPoint(150,0)); QMetaObject::invokeMethod(autoTimer,"timeout");
        require(horizontalBar->value()==0,"cursor left of anchor scrolls back");
#ifdef Q_OS_WIN
        using namespace NativeScrollCursor;
        const QList<QPair<QPoint,Direction>> directions={
            {{150,0},Right},{{-150,0},Left},{{150,150},DownRight},{{-150,-150},UpLeft},
            {{-150,150},DownLeft},{{150,-150},UpRight},{{12,-12},Neutral}
        };
        for(const auto& [offset,direction]:directions) {
            QCursor::setPos(global+offset);
            QMetaObject::invokeMethod(autoTimer,"timeout");
            require(handle(direction) && QApplication::overrideCursor()->pixmap().cacheKey()==cursor(direction).pixmap().cacheKey(),
                    "horizontal and diagonal autoscroll use the corresponding native cursors");
        }
#endif
        view->setZoom(previousScale); view->setFit(previousFit); app.processEvents();
        QCursor::setPos(global+QPoint(0,150));
        int before=scrollArea->verticalScrollBar()->value(); QMetaObject::invokeMethod(autoTimer,"timeout");
        require(scrollArea->verticalScrollBar()->value()>before,"cursor below anchor scrolls down");
#ifdef Q_OS_WIN
        require(QApplication::overrideCursor()->pixmap().cacheKey()==NativeScrollCursor::cursor(NativeScrollCursor::Down).pixmap().cacheKey(),"downward scrolling uses Windows down cursor");
        if(QApplication::platformName()=="windows") require(GetCursor()==NativeScrollCursor::handle(NativeScrollCursor::Down),"native Windows cursor handle is installed for downward scrolling");
#endif
        QCursor::setPos(global-QPoint(0,150)); QMetaObject::invokeMethod(autoTimer,"timeout");
        require(scrollArea->verticalScrollBar()->value()==before,"cursor above anchor scrolls up");
#ifdef Q_OS_WIN
        require(QApplication::overrideCursor()->pixmap().cacheKey()==NativeScrollCursor::cursor(NativeScrollCursor::Up).pixmap().cacheKey(),"upward scrolling uses Windows up cursor");
#endif
        QCursor::setPos(global+QPoint(0,300)); QMetaObject::invokeMethod(autoTimer,"timeout");
        require(scrollArea->verticalScrollBar()->value()-before>50,"autoscroll accelerates at greater distance");

        QKeyEvent escapeScroll(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier); QApplication::sendEvent(view,&escapeScroll);
        require(!autoTimer->isActive() && !QApplication::overrideCursor(),"Escape restores cursor");
        QApplication::sendEvent(view,&middle); QApplication::sendEvent(view,&middle);
        require(!autoTimer->isActive(),"another middle click stops scrolling");
        QMouseEvent middleDouble(QEvent::MouseButtonDblClick,local,global,Qt::MiddleButton,Qt::MiddleButton,Qt::NoModifier);
        QApplication::sendEvent(view,&middleDouble); require(autoTimer->isActive(),"rapid middle click restarts scrolling");
        QApplication::sendEvent(view,&middleDouble); require(!autoTimer->isActive() && !QApplication::overrideCursor(),"rapid middle click stops scrolling cleanly");
        window.findChild<QAction*>("toggleAnnotations")->setChecked(true); app.processEvents();
        QLabel* filterLabel=nullptr; for(auto label:window.findChildren<QLabel*>()) if(label->text()=="Filtro:") filterLabel=label;
        require(filterLabel && std::abs(filterLabel->geometry().center().y()-typeFilter->geometry().center().y())<3,"filter label and dropdown share row");
        tabs->setCurrentIndex(1);
        window.findChild<QAction*>("editTool0")->trigger();
        view->setFocus();
        QPointF textPoint=view->devicePoint(view->pdf.annotationRect(0).center());
        QMouseEvent choose(QEvent::MouseButtonPress,textPoint,view->mapToGlobal(textPoint.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&choose);
        QKeyEvent removeText(QEvent::KeyPress,Qt::Key_Delete,Qt::NoModifier); QApplication::sendEvent(view,&removeText);
        require(view->pdf.annotationCount()==0,"Delete removes selected text box");
        window.findChild<QAction*>("undoAction")->trigger(); require(view->pdf.annotationCount()==1,"delete can be undone");
        for(int kind=0;kind<3;++kind) {
            int beforeDelete=view->pdf.annotationCount();
            bool created=kind==0 ? view->pdf.note({350,500},"Comentario para borrar") : kind==1 ? view->pdf.ink({{300,400},{400,400}}) : view->pdf.highlight(0,4);
            require(created,"create annotation for selection deletion"); view->refresh();
            QPointF target=view->devicePoint(view->pdf.annotationRect(beforeDelete).center());
            QMouseEvent click(QEvent::MouseButtonPress,target,view->mapToGlobal(target.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(view,&click); require(view->selectedAnnotation==beforeDelete,"Select detects comment ink and highlight");
            QApplication::sendEvent(view,&removeText); require(view->pdf.annotationCount()==beforeDelete,"Delete removes selected annotation of each type");
        }
        for(auto tool:{PageView::Note,PageView::Pen,PageView::Text}) {
            view->tool=tool; QPointF target=view->devicePoint({300,500});
            QMouseEvent hover(QEvent::MouseMove,target,view->mapToGlobal(target.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(view,&hover);
            require(view->cursor().shape()==(tool==PageView::Text ? Qt::IBeamCursor : Qt::CrossCursor),"tool cursor matches precision mode");
        }
        view->tool=PageView::Select;
        int beforeEnter=view->pdf.annotationCount(); view->beginText({100,500});
        auto enterInput=view->findChild<QTextEdit*>("inlineTextInput");
        for(auto input:view->findChildren<QTextEdit*>("inlineTextInput")) if(input->isVisible()) enterInput=input;
        enterInput->setPlainText("Primera"); enterInput->moveCursor(QTextCursor::End);
        QKeyEvent newline(QEvent::KeyPress,Qt::Key_Return,Qt::ShiftModifier); QApplication::sendEvent(enterInput,&newline);
        require(enterInput->toPlainText()=="Primera\n" && view->pdf.annotationCount()==beforeEnter,"Shift Enter adds newline without committing");
        enterInput->insertPlainText("Segunda"); QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier); QApplication::sendEvent(enterInput,&enter);
        require(view->pdf.annotationCount()==beforeEnter+1 && view->pdf.annotationContents(beforeEnter)=="Primera\nSegunda","Enter commits inline text with newline");
        window.findChild<QAction*>("undoAction")->trigger();
        bool commentAccepted=false;
        rotate->setShortcut(QKeySequence(Qt::Key_R));
        QTimer::singleShot(0,[&]{ auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget()); if(!dialog) return; auto input=dialog->findChild<QPlainTextEdit*>(); if(!input) { dialog->reject(); return; } input->setPlainText("Comentario"); input->moveCursor(QTextCursor::End); QApplication::sendEvent(input,&newline); input->insertPlainText("Segunda"); QApplication::sendEvent(input,&enter); if(dialog->isVisible()) dialog->reject(); });
        auto commentValue=studyMultilineText(&window,"Comentario de prueba",{},&commentAccepted);
        require(commentAccepted && commentValue=="Comentario\nSegunda","comments use Enter to accept and Shift Enter for newline");
        bool letterCommentAccepted=false;
        QTimer::singleShot(0,[&]{
            auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if(!dialog) return;
            auto input=dialog->findChild<QPlainTextEdit*>();
            if(!input) { dialog->reject(); return; }
            QKeyEvent letter(QEvent::KeyPress,Qt::Key_R,Qt::NoModifier,"r");
            QApplication::sendEvent(input,&letter);
            require(input->toPlainText()=="r" && view->rotation==0,"comment dialog receives letter assigned to global shortcut");
            dialog->accept();
        });
        auto letterComment=studyMultilineText(&window,"Comentario con atajo",{},&letterCommentAccepted);
        require(letterCommentAccepted && letterComment=="r","comment text survives single letter shortcut");
        {
            const QString longComment=QString("Comentario largo sin saltos automáticos. ").repeated(12)+QString(180,'W')+"\nSalto manual conservado.";
            GpdfCommentDialog dialog(&window,"Ajuste visual del comentario",longComment);
            dialog.resize(360,240); dialog.show(); app.processEvents();
            auto editor=dialog.findChild<QPlainTextEdit*>();
            require(editor && editor->document()->firstBlock().layout()->lineCount()>1,"long comments wrap visually at editor width");
            require(editor->horizontalScrollBar()->maximum()==0,"long words wrap without horizontal scrolling");
            require(editor->toPlainText()==longComment && dialog.textValue()==longComment && editor->document()->blockCount()==2,"visual wrapping preserves exact text and manual paragraph break");
            const int narrowLines=editor->document()->firstBlock().layout()->lineCount();
            dialog.resize(700,240); app.processEvents();
            require(editor->document()->firstBlock().layout()->lineCount()<narrowLines && dialog.textValue()==longComment,"comment wrapping adapts to resized editor without changing text");
            if(!output.isEmpty()) dialog.grab().save(output+"/comment-word-wrap.png");
            dialog.close();
        }
        rotate->setShortcut(QKeySequence("Ctrl+R"));
        require(window.findChild<QAction*>("selectAllAction")->shortcut()==QKeySequence("Ctrl+Shift+A"),"select all shortcut changed");
        QKeyEvent annotationsKey(QEvent::KeyPress,Qt::Key_N,Qt::ControlModifier); bool visible=window.findChild<QAction*>("toggleAnnotations")->isChecked(); QApplication::sendEvent(view,&annotationsKey);
        require(window.findChild<QAction*>("toggleAnnotations")->isChecked()!=visible,"Ctrl N toggles annotations");
        window.findChild<QAction*>("goFirst")->trigger();
        window.findChild<QAction*>("goLast")->trigger(); require(view->pdf.pageIndex()==1,"go to document end");
        window.findChild<QAction*>("goBack")->trigger(); require(view->pdf.pageIndex()==0,"navigation back");
        window.findChild<QAction*>("goForward")->trigger(); require(view->pdf.pageIndex()==1,"navigation forward");
        bool propertiesShown=false;
        QTimer::singleShot(0,[&]{ for(auto widget:QApplication::topLevelWidgets()) if(widget->objectName()=="propertiesDialog") { auto dialog=qobject_cast<QDialog*>(widget); propertiesShown=dialog->findChildren<QLineEdit*>().size()>=15; if(!output.isEmpty()) dialog->grab().save(output+"/light-properties.png"); dialog->accept(); } });
        window.findChild<QAction*>("propertiesAction")->trigger(); require(propertiesShown,"file properties show metadata and file details");
        bool shortcutsShown=false;
        QTimer::singleShot(0,[&]{ for(auto widget:QApplication::topLevelWidgets()) if(widget->objectName()=="shortcutsDialog") {
            auto dialog=qobject_cast<QDialog*>(widget); auto table=dialog->findChild<QTableWidget*>("shortcutsTable"); shortcutsShown=table && table->rowCount()>30 && table->columnCount()==3;
            int f2Count=0; QHash<QString,QString> assignedShortcuts;
            int rotationCount=0;
            for(int row=0;row<table->rowCount();++row) {
                require(!table->item(row,0)->text().trimmed().isEmpty(),"every shortcut has a visible function name");
                auto title=table->item(row,0)->text();
                require(title!="Original" && title!="90° a la derecha" && title!="180°" && title!="90° a la izquierda","fixed orientations are absent from shortcut configuration");
                auto key=qobject_cast<QKeySequenceEdit*>(table->cellWidget(row,1))->keySequence();
                if(title=="Girar 90° a la derecha") { ++rotationCount; require(key==QKeySequence("Ctrl+R"),"incremental rotation uses Ctrl R"); }
                if(!key.isEmpty()) {
                    auto sequence=key.toString(QKeySequence::PortableText); auto name=table->item(row,0)->text();
                    if(assignedShortcuts.contains(sequence)) require(sequence=="Return" && ((name.startsWith("Confirmar texto") && assignedShortcuts[sequence].startsWith("Buscar /")) || (name.startsWith("Buscar /") && assignedShortcuts[sequence].startsWith("Confirmar texto"))),"shortcut assignments have no overlapping functions");
                    assignedShortcuts.insert(sequence,name);
                }
                if(key==QKeySequence("F2")) { ++f2Count; require(table->item(row,0)->text()=="Comentario","F2 belongs only to Comentario"); }
            }
            require(f2Count==1 && window.findChild<QAction*>("editSelectedAnnotationAction")->shortcut().isEmpty(),"legacy invisible F2 does not conflict");
            require(rotationCount==1,"shortcut configuration has exactly one rotation action");
            for(int row=0;row<table->rowCount();++row) if(table->item(row,0)->text()=="Final del documento") {
                qobject_cast<QKeySequenceEdit*>(table->cellWidget(row,1))->setKeySequence(QKeySequence("Alt+End"));
                qobject_cast<QKeySequenceEdit*>(table->cellWidget(row,2))->setKeySequence(QKeySequence("Alt+Shift+End"));
            }
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
        } });
        window.findChild<QAction*>("configureShortcutsAction")->trigger();
        require(shortcutsShown && window.findChild<QAction*>("goLast")->shortcut()==QKeySequence("Alt+End"),"shortcut dialog applies customization");
        { Window restored; require(restored.findChild<QAction*>("goLast")->shortcuts()==QList<QKeySequence>{QKeySequence("Alt+End"),QKeySequence("Alt+Shift+End")},"both custom shortcuts persist across windows"); }
        window.findChild<QAction*>("goFirst")->trigger(); QKeyEvent customLast(QEvent::KeyPress,Qt::Key_End,Qt::AltModifier); QApplication::sendEvent(view,&customLast);
        require(view->pdf.pageIndex()==1,"customized navigation shortcut works");
        window.findChild<QAction*>("goFirst")->trigger();
        QKeyEvent alternateLast(QEvent::KeyPress,Qt::Key_End,Qt::AltModifier|Qt::ShiftModifier); QApplication::sendEvent(view,&alternateLast);
        require(view->pdf.pageIndex()==1,"second navigation shortcut works");
        QFile originalFile(second); require(originalFile.open(QIODevice::ReadOnly),"read original before recovery"); auto originalBytes=originalFile.readAll(); originalFile.close();
        window.findChild<QComboBox*>("viewMode")->setCurrentIndex(1); window.findChild<QSpinBox*>("zoomPercent")->setValue(150);
        view->beginText({100,600}); window.findChild<QTextEdit*>("inlineTextInput")->setPlainText("Borrador en progreso");
        require(window.saveSession(),"checkpoint document session");
        require(originalFile.open(QIODevice::ReadOnly) && originalFile.readAll()==originalBytes,"recovery never overwrites original"); originalFile.close();
        {
            Window recovered;
            QTimer::singleShot(0,[&]{ for(auto widget:QApplication::topLevelWidgets()) if(auto box=qobject_cast<QMessageBox*>(widget)) box->button(QMessageBox::Yes)->click(); });
            recovered.restoreSession();
            auto recoveredTabs=recovered.findChild<QTabBar*>("documentTabs"); PageView* recoveredView=nullptr;
            for(auto widget:recovered.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) recoveredView=page;
            require(recoveredTabs->count()==2 && recoveredTabs->currentIndex()==1,"session restores documents and active tab");
            require(recoveredView && recoveredView->pdf.dirty() && !recoveredView->pdf.documentAnnotations().isEmpty() && recoveredView->pdf.documentAnnotations().first().text=="Segundo documento","crash recovery restores unsaved annotations");
            require(recoveredView->pdf.pageIndex()==1,"session restores current page");
            require(recoveredView->mode==PageView::Single && recoveredView->scale==1.5,"session restores view and zoom");
            auto draft=recovered.findChild<QTextEdit*>("inlineTextInput"); require(draft && draft->toPlainText()=="Borrador en progreso","recovery restores uncommitted inline text");
        }
        view->cancelText();
        save->trigger();
        window.findChild<QAction*>("closeDocumentAction")->trigger(); app.processEvents();
        require(tabs->count()==1 && tabsToolbar->isHidden() && view->pdf.pageCount()==5,"closing to one document hides document tabs");
        save->trigger();
        window.findChild<QAction*>("closeDocumentAction")->trigger();
        require(tabs->count()==0 && !view->pdf.loaded(),"close last tab returns start");
        QString large=directory.path()+"/large.pdf";
        { PdfDocument engine; require(engine.createSample(100),"large document fixture"); engine.setPage(99); require(engine.note({60,650},"Última página"),"late annotation fixture"); require(engine.saveCopy(large),"large fixture saved"); }
        window.openDocument(large); window.findChild<QAction*>("toggleAnnotations")->setChecked(true); app.processEvents();
        int heartbeats=0; qint64 longestHeartbeatGap=0; QElapsedTimer heartbeatGap; heartbeatGap.start();
        QTimer heartbeat; heartbeat.setInterval(0); QObject::connect(&heartbeat,&QTimer::timeout,[&]{ longestHeartbeatGap=std::max(longestHeartbeatGap,heartbeatGap.restart()); ++heartbeats; }); heartbeat.start();
        searchInput->setText("select"); QMetaObject::invokeMethod(searchInput,"returnPressed");
        QElapsedTimer largeTimeout; largeTimeout.start(); while(results->count()<100 && largeTimeout.elapsed()<8000) app.processEvents(QEventLoop::AllEvents,20);
        heartbeat.stop(); require(results->count()==100 && heartbeats>0 && longestHeartbeatGap<150,"large document search keeps event loop responsive");
        require(window.findChild<QListWidget*>("annotationList")->count()==1,"large document annotations indexed in background");
        searchInput->setText("Page"); QMetaObject::invokeMethod(searchInput,"returnPressed"); window.openDocument(second); app.processEvents();
        require(results->count()==0 && view->pdf.pageCount()==2,"switching document cancels stale search jobs");
        QString bookmarksFile=QString(GPDF_SOURCE_DIR)+"/tests/data/bookmarks.pdf";
        require(QFileInfo::exists(bookmarksFile),"bookmark fixture exists independently of executable output directory");
        window.openDocument(bookmarksFile); window.findChild<QAction*>("showBookmarksAction")->trigger(); app.processEvents();
        auto bookmarkTree=window.findChild<QTreeWidget*>("documentBookmarks");
        require(bookmarkTree->topLevelItemCount()==2 && bookmarkTree->topLevelItem(0)->childCount()==1,"native PDF bookmark hierarchy");
        bookmarkTree->itemClicked(bookmarkTree->topLevelItem(0)->child(0),0); require(view->pdf.pageIndex()==1,"bookmark navigates to target page");
        window.findChild<QAction*>("showThumbnailsAction")->trigger(); app.processEvents();
        auto thumbs=window.findChild<QListWidget*>("thumbnails"); QElapsedTimer thumbsWait; thumbsWait.start(); while(thumbs->item(0)->icon().isNull() && thumbsWait.elapsed()<3000) app.processEvents();
        require(thumbs->count()==2 && !thumbs->item(0)->icon().isNull(),"thumbnails render asynchronously");
        thumbs->itemClicked(thumbs->item(0)); require(view->pdf.pageIndex()==0,"thumbnail navigates to page"); snapshot("study-navigation");
        thumbs->setFocus(); QKeyEvent nextThumbnail(QEvent::KeyPress,Qt::Key_Down,Qt::NoModifier); QApplication::sendEvent(thumbs,&nextThumbnail);
        require(view->pdf.pageIndex()==1 && thumbs->currentRow()==1,"thumbnail down arrow selects and navigates");
        auto thumbnailPoint=thumbs->visualItemRect(thumbs->item(0)).center();
        QMouseEvent thumbnailPress(QEvent::MouseButtonPress,thumbnailPoint,thumbs->viewport()->mapToGlobal(thumbnailPoint),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent thumbnailRelease(QEvent::MouseButtonRelease,thumbnailPoint,thumbs->viewport()->mapToGlobal(thumbnailPoint),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(thumbs->viewport(),&thumbnailPress); QApplication::sendEvent(thumbs->viewport(),&thumbnailRelease);
        require(view->pdf.pageIndex()==0 && thumbs->currentRow()==0,"real thumbnail mouse click navigates and keeps selection");
        const auto thumbnailSize=thumbs->item(0)->icon().availableSizes().value(0);
        require(!thumbnailSize.isEmpty() && thumbnailSize.width()<=140 && thumbnailSize.height()<=190,"thumbnail bitmap is bounded in both dimensions");
        int thumbnailResets=0;
        auto thumbnailResetConnection=QObject::connect(thumbs->model(),&QAbstractItemModel::modelReset,[&]{ ++thumbnailResets; });
        QElapsedTimer navigationTimer; navigationTimer.start();
        for(int step=0;step<100;++step) window.findChild<QAction*>(step%2 ? "goFirst" : "goLast")->trigger();
        const double navigationMs=navigationTimer.nsecsElapsed()/1000000.0;
        require(view->pdf.pageIndex()==0 && thumbnailResets==0,"repeated navigation retains the thumbnail model");
        auto primaryHighlight=window.findChild<QAction*>("highlightAction"); auto secondaryHighlight=window.findChild<QAction*>("secondaryHighlightAction");
        require(primaryHighlight->shortcut()==QKeySequence("Ctrl+S") && secondaryHighlight->shortcut()==QKeySequence("Ctrl+Shift+S"),"two highlight shortcuts");
        require(view->highlightColor.alpha()==204 && view->secondaryHighlightColor.alpha()==204,"eighty percent highlight opacity");
        require(view->secondaryHighlightColor.rgb()==QColor("#e88810").rgb(),"secondary defaults orange");
        view->first=0; view->last=5; int beforePrimary=view->pdf.annotationCount(); view->setFocus();
        QKeyEvent primaryKey(QEvent::KeyPress,Qt::Key_S,Qt::ControlModifier); QApplication::sendEvent(view,&primaryKey);
        require(view->pdf.annotationCount()==beforePrimary+1,"Ctrl S keyboard event highlights selection after migration");
        require(thumbnailResets==0,"editing annotation retains thumbnail items and PDF outline");
        QObject::disconnect(thumbnailResetConnection);
        std::cout<<"NAVIGATION_AUDIT steps=100 ms="<<navigationMs<<" thumbnail_model_resets="<<thumbnailResets<<'\n';
        window.findChild<QAction*>("undoAction")->trigger(); snapshot("before-wheel-zoom");
        view->first=0; view->last=5; int beforeHighlights=view->pdf.annotationCount(); QKeyEvent secondaryKey(QEvent::KeyPress,Qt::Key_S,Qt::ControlModifier|Qt::ShiftModifier); QApplication::sendEvent(view,&secondaryKey);
        require(view->pdf.annotationCount()==beforeHighlights+1,"secondary shortcut creates highlight");
        require(view->pdf.annotationColor(beforeHighlights).rgb()==view->secondaryHighlightColor.rgb(),"secondary highlight color");
        window.findChild<QAction*>("undoAction")->trigger();
        snapshot("zoom-preview-ready");
        // Await an actual baseline image, rather than a fixed number of event-loop turns.
        auto pageDarkPixels=[&]{ auto image=view->grab(view->activeRect().toRect()).toImage(); int count=0; for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x) if(image.pixelColor(x,y).lightness()<100) ++count; return count; };
        QElapsedTimer baselineWait; baselineWait.start();
        while(pageDarkPixels()<=100 && baselineWait.elapsed()<3000) { app.processEvents(); QThread::msleep(1); }
        require(pageDarkPixels()>100,"zoom baseline rendering ready");
        std::unique_lock previewGuard(PdfDocument::apiMutex());
        zoomPercent->setValue(100); double beforeWheel=view->scale;
        QWheelEvent halfWheel(QPointF(20,20),QPointF(20,20),QPoint(),QPoint(0,60),Qt::NoButton,Qt::ControlModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(view,&halfWheel); require(view->scale==beforeWheel,"fractional wheel event waits for a full wheel step");
        QApplication::sendEvent(view,&halfWheel); require(qFuzzyCompare(view->scale,beforeWheel+0.25),"fractional wheel events accumulate into twenty-five-percent steps");
        beforeWheel=view->scale;
        QWheelEvent wheel(QPointF(20,20),QPointF(20,20),QPoint(),QPoint(0,120),Qt::NoButton,Qt::ControlModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(view,&wheel); require(qFuzzyCompare(view->scale,beforeWheel+0.25),"control wheel zooms exactly twenty-five percent");
        auto zoomPreview=view->grab(view->activeRect().toRect()).toImage(); int darkPixels=0;
        for(int y=0;y<zoomPreview.height();++y) for(int x=0;x<zoomPreview.width();++x) if(zoomPreview.pixelColor(x,y).lightness()<100) ++darkPixels;
        require(darkPixels>100,"zoom retains previous page rendering while replacement is pending");
        previewGuard.unlock();
        auto verifyToolbarMargins=[&] {
            QStyleOptionToolBar option;
            option.initFrom(toolbar);
            auto* style=toolbar->style();
            const int margin=style->pixelMetric(QStyle::PM_ToolBarItemMargin,&option,toolbar)
                           + style->pixelMetric(QStyle::PM_ToolBarFrameWidth,&option,toolbar);
            require(margin>=2 && toolbar->layout()->contentsMargins()==QMargins(margin,margin-2,margin,margin-2),
                    "main toolbar uses the same margin at each vertical edge");
            auto searchButton=toolbar->findChild<QToolButton*>("searchToggle");
            auto searchSeparator=toolbar->findChild<QFrame*>("searchToolsSeparator");
            const qreal searchCenter=searchButton->mapTo(toolbar,QPoint()).x()+searchButton->width()/2.0;
            const qreal separatorCenter=searchSeparator->mapTo(toolbar,QPoint()).x()+searchSeparator->width()/2.0;
            require(std::abs(searchCenter-separatorCenter/2.0)<=1.0,
                    "search button is centered between the toolbar edge and the separator");
        };
        verifyToolbarMargins();
        const int lightMenuRow=menuView->actionGeometry(menuItems.first()).height();
        auto unmodified=view->pdf.render(1); auto dark=window.findChild<QAction*>("darkModeAction"); dark->trigger(); require(view->darkMode && view->pdf.render(1)==unmodified,"dark mode only changes display"); snapshot("study-dark");
        verifyToolbarMargins();
        const auto toolbarImage=toolbar->grab().toImage();
        const int toolbarSample=toolbarImage.width()*4/5;
        const QColor toolbarBackground=toolbar->palette().color(QPalette::Window);
        const QColor lowerEdge=toolbarImage.pixelColor(toolbarSample,toolbarImage.height()-1);
        const QColor lowerNeighbor=toolbarImage.pixelColor(toolbarSample,toolbarImage.height()-2);
        require((lowerEdge==toolbarBackground || lowerNeighbor==toolbarBackground) &&
                lowerEdge.lightness()>=toolbarBackground.lightness() && lowerNeighbor.lightness()>=toolbarBackground.lightness(),
                "dark toolbar has no darker shadow below its background");
        require(menuView->actionGeometry(menuItems.first()).height()==22 && lightMenuRow>20,
                "dark Qt menu rows are 22 logical pixels");
        require(QFontInfo(window.menuBar()->font()).pixelSize()==12 && QFontInfo(menuView->font()).pixelSize()==12,
                "dark menu titles and rows match the Windows menu font size");
        require(!window.menuBar()->isHidden() && window.menuBar()->actions().size()==7,"dark menu bar exposes six menus and the direct Workbench action");
        const auto darkMenus=window.menuBar()->actions();
        require(QKeySequence::mnemonic(darkMenus[4]->text())==QKeySequence("Alt+T") &&
                QKeySequence::mnemonic(darkMenus[5]->text())==QKeySequence("Alt+W") &&
                QKeySequence::mnemonic(darkMenus[6]->text())==QKeySequence("Alt+Y"),
                "dark menu bar exposes the Spanish Alt access keys");
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") require(GetMenu(reinterpret_cast<HWND>(window.winId()))==nullptr,"dark mode replaces native menu with themed Qt menu");
#endif
        require(view->grab(QRect(view->activeRect().topLeft().toPoint()+QPoint(20,20),QSize(1,1))).toImage().pixelColor(0,0)==Qt::white,"dark pages stay white");
        checkToolIcons(true);
        auto darkSearch=window.findChild<QWidget*>("searchPanel"); auto annotationPanel=list->parentWidget();
        bool searchWasVisible=!darkSearch->isHidden(),annotationsWereVisible=!annotationPanel->isHidden();
        darkSearch->show(); annotationPanel->show(); app.processEvents();
        for(auto widget:{static_cast<QWidget*>(list),static_cast<QWidget*>(window.findChild<QListWidget*>("searchResults")),static_cast<QWidget*>(searchInput),static_cast<QWidget*>(typeFilter)})
            require(widget->palette().color(QPalette::Text).lightness()>180,"dark panel text remains light");
        require(searchInput->palette().color(QPalette::PlaceholderText).lightness()>140,"dark placeholders remain readable");
        // Render real controls so native Windows styling cannot silently ignore the theme.
        auto checkDarkScrollbars=[&](QWidget* parent) {
            for(auto orientation:{Qt::Vertical,Qt::Horizontal}) {
                QScrollBar bar(orientation,parent); bar.setRange(0,100); bar.setPageStep(10); bar.setValue(50);
                bar.resize(orientation==Qt::Vertical ? QSize(14,160) : QSize(160,14));
                bar.ensurePolished(); auto pixels=bar.grab().toImage();
                require(pixels.pixelColor(1,1).lightness()<80,"night scrollbar track stays dark in both orientations");
                auto center=pixels.pixelColor(pixels.width()/2,pixels.height()/2);
                require(center.lightness()>80 && center.lightness()<180,"night scrollbar thumb remains visible");
            }
        };
        checkDarkScrollbars(window.findChild<QListWidget*>("searchResults"));
        checkDarkScrollbars(list);
        { QDialog dialog(&window); QTextEdit editor(&dialog); checkDarkScrollbars(&editor); }
        bool darkBookmarkDialog=false;
        QTimer::singleShot(0,[&]{ if(auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { darkBookmarkDialog=dialog->palette().color(QPalette::Window).lightness()<100; if(!output.isEmpty()) dialog->grab().save(output+"/dark-bookmark-dialog.png"); dialog->reject(); } });
        window.findChild<QAction*>("addPersonalBookmarkAction")->trigger(); require(darkBookmarkDialog,"bookmark dialog uses dark background");
        bool printReentryBlocked=false;
        QTimer::singleShot(0,[&]{
            auto preview=qobject_cast<QPrintPreviewDialog*>(QApplication::activeModalWidget());
            if(!preview) return;
            window.findChild<QAction*>("printAction")->trigger();
            printReentryBlocked=QApplication::activeModalWidget()==preview;
            preview->reject();
        });
        window.findChild<QAction*>("printPreviewAction")->trigger();
        require(printReentryBlocked,"printing cannot open a second dialog while preview is active");
        for(const auto& name:{"propertiesAction","configureShortcutsAction","goPage","printPreviewAction"}) {
            bool themed=false;
            QTimer::singleShot(0,[&]{ if(auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) { themed=dialog->palette().color(QPalette::Window).lightness()<100; if(!output.isEmpty()) dialog->grab().save(output+"/dark-"+QString(name)+".png"); dialog->reject(); } });
            window.findChild<QAction*>(name)->trigger(); require(themed,"application dialog follows night theme");
        }
        // Native Print dialog dismissal test temporarily omitted at the user's request.
        if(QApplication::platformName()=="offscreen") {
            for(const auto& name:{"openFileAction","saveAsFileAction","exportAnnotationsAction"}) {
                bool nativeAllowed=false;
                QTimer::singleShot(0,[&]{ if(auto dialog=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                    nativeAllowed=!dialog->testOption(QFileDialog::DontUseNativeDialog);
                    dialog->reject();
                } });
                window.findChild<QAction*>(name)->trigger();
                require(nativeAllowed,"file dialog allows the native picker");
            }
        }
        auto navTabs=window.findChild<QTabWidget*>("navigationPanel"); int previousNavigation=navTabs->currentIndex(); navTabs->setCurrentIndex(2);
        if(!output.isEmpty()) iconToolbar->grab().save(output+"/tool-icons-dark.png");
        snapshot("dark-panels"); navTabs->setCurrentIndex(previousNavigation);
        darkSearch->setVisible(searchWasVisible); annotationPanel->setVisible(annotationsWereVisible);
        dark->trigger();
        require(list->palette().color(QPalette::Text).lightness()<100,"light panel text restored");
        app.processEvents();
        for(auto group:{QPalette::Active,QPalette::Inactive,QPalette::Disabled}) {
            for(auto widget:window.findChildren<QWidget*>()) {
                if(widget->objectName()=="professionalExitHint" || widget->objectName()=="fileDropOutline") continue;
                for(auto role:{QPalette::Window,QPalette::Base,QPalette::Button,QPalette::AlternateBase,QPalette::ToolTipBase})
                    require(widget->palette().color(group,role).lightness()>200,"all light UI surfaces restored after dark mode");
            }
        }
        for(const auto* name:{"propertiesAction","configureShortcutsAction","goPage","saveAsFileAction","exportAnnotationsAction","openFileAction"}) {
            bool lightDialog=false;
            QTimer::singleShot(0,[&]{ if(auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                lightDialog=dialog->palette().color(QPalette::Window).lightness()>200 && dialog->palette().color(QPalette::Text).lightness()<100;
                if(!output.isEmpty()) dialog->grab().save(output+"/light-"+QString(name)+".png");
                dialog->reject();
            } });
            window.findChild<QAction*>(name)->trigger(); require(lightDialog,"new dialogs follow restored light theme");
        }
        checkToolIcons(false); if(!output.isEmpty()) iconToolbar->grab().save(output+"/tool-icons-light.png");
        auto full=window.findChild<QAction*>("fullscreenAction"); full->trigger(); app.processEvents(); require(window.isFullScreen(),"fullscreen enters");
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") require(GetMenu(reinterpret_cast<HWND>(window.winId()))==nullptr,"fullscreen hides native menu");
#endif
        full->trigger(); app.processEvents(); require(!window.isFullScreen(),"fullscreen exits");
        QRect previousNormal=window.geometry(); window.showMaximized(); app.processEvents();
#ifdef Q_OS_WIN
        FullscreenFrameWatch frameWatch;
        if(QApplication::platformName()=="windows") { frameWatch.hwnd=reinterpret_cast<HWND>(window.winId()); GetWindowRect(frameWatch.hwnd,&frameWatch.expected); }
#endif
        full->trigger(); app.processEvents(); require(window.isFullScreen(),"fullscreen enters from maximized state");
#ifdef Q_OS_WIN
        if(frameWatch.hwnd) app.installNativeEventFilter(&frameWatch);
#endif
        full->trigger(); app.processEvents(); require(window.isMaximized() && !window.isMinimized(),"fullscreen restores maximized state");
#ifdef Q_OS_WIN
        if(frameWatch.hwnd) { app.removeNativeEventFilter(&frameWatch); require(frameWatch.observed>0 && !frameWatch.collapsed,"fullscreen exit never displays a reduced intermediate native frame"); }
#endif
        full->trigger(); app.processEvents(); QKeyEvent leaveFull(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier); QApplication::sendEvent(view,&leaveFull); app.processEvents();
        require(window.isMaximized() && !full->isChecked(),"Escape restores maximized state and action checkbox");
        window.showNormal(); app.processEvents();
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") require(window.geometry()==previousNormal,"fullscreen transition preserves normal restore geometry");
#endif
        window.setGeometry(previousNormal); app.processEvents();
        QRect normalBeforeFull=window.geometry(); full->trigger(); app.processEvents(); full->trigger(); app.processEvents();
        require(!window.isMaximized() && window.geometry()==normalBeforeFull,"fullscreen restores normal geometry");
        QSize normalSize=window.size(); window.resize(1095,760); app.processEvents(); require(window.width()==1095,"window can shrink to requested width");
        auto centerToolbar=window.findChild<QToolBar*>("centerTools");
        require(zoomPercent->isVisible() && centerToolbar->geometry().bottom()<=window.findChild<QWidget*>("toolbarHost")->height(),"compact toolbar keeps zoom visible");
        require(centerToolbar->width()>=centerToolbar->sizeHint().width(),"compact toolbar does not overflow page and zoom controls"); snapshot("compact-toolbar");
        auto toolbarGrid=qobject_cast<QGridLayout*>(toolbarHost->layout());
        int row,column,rowSpan,columnSpan;
        toolbarGrid->getItemPosition(toolbarGrid->indexOf(centerToolbar),&row,&column,&rowSpan,&columnSpan);
        require(row==0,"shrinking the window keeps reading controls in the toolbar's first row");
        auto leftTools=window.findChild<QWidget*>("toolbarLeft");
        auto rightTools=window.findChild<QWidget*>("toolbarRight");
        require(centerToolbar->x()>leftTools->geometry().right() && centerToolbar->geometry().right()<rightTools->x(),
                "reading controls fit between the side groups at narrow widths");
        window.resize(1600,760); app.processEvents();
        require(std::abs(centerToolbar->geometry().center().x()-toolbarHost->rect().center().x())<=1,
                "reading controls align with the toolbar midpoint when there is room");
        window.resize(normalSize); app.processEvents();
        auto thumbnailList=window.findChild<QListWidget*>("thumbnails"); require(thumbnailList->movement()==QListView::Static && thumbnailList->dragDropMode()==QAbstractItemView::NoDragDrop,"thumbnails cannot be rearranged");
        require(window.exportAnnotationsTo(directory.path()+"/summary.html"),"export all document annotations"); QFile summary(directory.path()+"/summary.html"); require(summary.open(QIODevice::ReadOnly),"read exported summary"); auto summaryText=QString::fromUtf8(summary.readAll()); require(summaryText.contains("Página 1") && summaryText.contains("Página 2") && summaryText.contains("Movible"),"export includes page references and text");
        view->pdf.setPage(0); auto countBefore=view->pdf.annotationCount(); view->penColor=QColor(220,30,30,180); view->penWidth=6;
        require(view->pdf.ink({{100,450},{200,450}},view->penColor,view->penWidth),"formatted ink created"); view->refresh();
        window.findChild<QAction*>("editTool4")->trigger(); QPointF erasePoint=view->devicePoint({150,450});
        QMouseEvent hoverEraser(QEvent::MouseMove,erasePoint,view->mapToGlobal(erasePoint.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(view,&hoverEraser);
        require(view->tool==PageView::Eraser && view->cursor().shape()==Qt::BitmapCursor && window.findChild<QAction*>("editTool4")->isChecked() && !window.findChild<QAction*>("editTool3")->isChecked(),"eraser selected with custom cursor on page");
        if(!output.isEmpty()) {
            require(view->cursor().pixmap().save(output+"/eraser-cursor.png"),"save eraser cursor");
            require(window.findChild<QAction*>("editTool4")->icon().pixmap(96,96).save(output+"/eraser-icon.png"),"save eraser vector icon");
            snapshot("eraser-selected");
        }
        QMouseEvent eraseEvent(QEvent::MouseButtonPress,erasePoint,view->mapToGlobal(erasePoint.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(view,&eraseEvent);
        require(view->pdf.annotationCount()==countBefore,"eraser removes hit ink stroke"); window.findChild<QAction*>("undoAction")->trigger(); require(view->pdf.annotationCount()==countBefore+1,"eraser supports undo");
        QMouseEvent eraseRelease(QEvent::MouseButtonRelease,erasePoint,view->mapToGlobal(erasePoint.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(view,&eraseRelease);
        require(view->cursor().shape()==Qt::BitmapCursor,"eraser cursor persists after release");
        QPointF outsideEraserPage(-5,-5); QMouseEvent outsideMove(QEvent::MouseMove,outsideEraserPage,view->mapToGlobal(outsideEraserPage.toPoint()),Qt::NoButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(view,&outsideMove);
        require(view->cursor().shape()==Qt::ArrowCursor,"eraser cursor limited to page");
        {
            Window geometryWindow; geometryWindow.show(); geometryWindow.resize(1100,720); app.processEvents(); QSize savedWindowSize=geometryWindow.size(); geometryWindow.close();
            Window restoredWindow; restoredWindow.restoreWindow(); app.processEvents(); require(restoredWindow.size()==savedWindowSize,"window dimensions restored");
            QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("window/state",int(Qt::WindowMaximized)); restoredWindow.restoreWindow(); require(restoredWindow.isMaximized(),"maximized state restored");
            settings.setValue("window/state",int(Qt::WindowMinimized)); restoredWindow.restoreWindow(); require(!restoredWindow.isMinimized(),"startup never restores a minimized window");
        }
        {
            Window exporter; exporter.loadPath(fixture); exporter.openDocument(second);
            auto readBytes=[](const QString& path) { QFile file(path); if(!file.open(QIODevice::ReadOnly)) return QByteArray(); return file.readAll(); };
            auto original=readBytes(fixture), other=readBytes(second);
            require(!exporter.exportAnnotationsTo(second) && !exporter.exportAnnotationsTo(fixture),"export cannot overwrite either open PDF");
            auto exportWarning=exporter.findChild<QMessageBox*>("importantWarning");
            require(exportWarning && exportWarning->isVisible() && exportWarning->text().contains("documento abierto"),"export rejection is visible as a popup");
            require(readBytes(fixture)==original && readBytes(second)==other,"rejected export preserves PDF bytes");
            require(!exporter.exportAnnotationsTo(directory.path()+"/invalid.pdf"),"export requires supported extension");
            require(exporter.findChildren<QMessageBox*>("importantWarning").size()==1,"export warnings do not stack dialogs");
            exportWarning->close();
            for(const auto& extension:{"md","txt","html"}) require(exporter.exportAnnotationsTo(directory.path()+"/safe."+extension),"supported export formats remain available");
        }
        {
            QString cleanSelection=directory.path()+"/selection.pdf"; { PdfDocument sample; require(sample.createSample(2) && sample.saveCopy(cleanSelection),"clean selection regression fixture"); }
            Window selectionWindow; selectionWindow.show(); selectionWindow.loadPath(cleanSelection); selectionWindow.openDocument(second);
            auto tabs=selectionWindow.findChild<QTabBar*>("documentTabs"); tabs->setCurrentIndex(0); tabs->setCurrentIndex(1); tabs->setCurrentIndex(0);
            PageView* canvas=nullptr; for(auto widget:selectionWindow.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            require(canvas,"multi document selection canvas");
            auto settle=[&]{ for(int pass=0;pass<4;++pass) { app.processEvents(); canvas->workers.waitForDone(); } };
            settle(); auto rectangles=canvas->pdf.selectionRects(0,10); require(!rectangles.isEmpty(),"selection fixture geometry");
            canvas->searchPage=canvas->pdf.pageIndex(); canvas->searchRects=rectangles;
            auto point=canvas->deviceRect(rectangles.first()).center();
            QMouseEvent selectPress(QEvent::MouseButtonPress,point,canvas->mapToGlobal(point.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(canvas,&selectPress);
            require(canvas->searchPage==-1 && canvas->searchRects.isEmpty(),"manual selection clears search overlay after switching documents");
            canvas->first=0; canvas->last=10;
            const auto selectionBaseline=canvas->grab(canvas->deviceRect(rectangles.first()).toAlignedRect()).toImage();
            // A queued search result must not paint yellow over an active selection.
            canvas->searchPage=canvas->pdf.pageIndex(); canvas->searchRects=rectangles;
            auto selectionImage=canvas->grab(canvas->deviceRect(rectangles.first()).toAlignedRect()).toImage(); int blue=0,yellow=0;
            for(int y=0;y<selectionImage.height();++y) for(int x=0;x<selectionImage.width();++x) { auto color=selectionImage.pixelColor(x,y); if(color.blue()>color.red()+10 && color.blue()>color.green()+5) ++blue; if(color.red()>color.blue()+20 && color.green()>color.blue()+10) ++yellow; }
            if(!output.isEmpty()) selectionImage.save(output+"/selection-blue.png");
            // LCD glyph edges can contain yellow subpixels. Compare the full
            // selection to its baseline instead of mistaking those for a search overlay.
            if(blue<=20 || selectionImage!=selectionBaseline) std::cerr<<"Selection pixels: blue="<<blue<<", yellow="<<yellow<<"\n";
            require(blue>20 && selectionImage==selectionBaseline,"normal selection remains blue with active search and multiple documents");
            canvas->resetSelection(); canvas->searchPage=-1; canvas->searchRects.clear();
            selectionWindow.findChild<QComboBox*>("viewMode")->setCurrentIndex(2); settle();
            auto contentPixels=[&]{ auto image=canvas->grab(canvas->pageRects[0].toAlignedRect()).toImage(); int dark=0; for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x) if(image.pixelColor(x,y).lightness()<100) ++dark; return dark; };
            require(contentPixels()>100,"double page baseline rendering ready");
            selectionWindow.hide();
            canvas->newDocument(); canvas->setMode(PageView::Double);
            for(int pass=0;pass<6;++pass) { contentPixels(); app.processEvents(); canvas->workers.waitForDone(); app.processEvents(); }
            require(contentPixels()>100,"requested page rasters survive empty widget visibility during exposure transitions");
            selectionWindow.show(); settle();
            // A theme switch must not depend on a replacement raster arriving later.
            for(int toggle=0;toggle<20;++toggle) {
                canvas->setDarkMode(!canvas->darkMode);
                require(contentPixels()>100,"rapid theme switching retains PDF text without waiting for background renders");
            }
            // No event processing: replacement rasters cannot have reached the UI yet.
            canvas->setMode(PageView::Single);
            require(contentPixels()>100,"switch to single view keeps existing page visible before rendering completes");
            canvas->setMode(PageView::Double);
            require(contentPixels()>100,"switch to double view keeps existing page visible before rendering completes");
            canvas->setViewportSize(QSize(780,650));
            require(contentPixels()>100,"viewport resize retains page preview in double view");
            for(double scale:{1.4,1.6,1.8,1.3}) { canvas->setZoom(scale); require(contentPixels()>100,"rapid zoom retains visible page content"); }
            settle();
        }
        {
            QString readingPdf=directory.path()+"/reading.pdf"; { PdfDocument sample; require(sample.createSample(3) && sample.saveCopy(readingPdf),"reading persistence fixture"); }
            Window reader; reader.show(); reader.loadPath(readingPdf);
            PageView* canvas=nullptr; for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            reader.findChild<QComboBox*>("viewMode")->setCurrentIndex(1); reader.findChild<QSpinBox*>("zoomPercent")->setValue(175); reader.findChild<QAction*>("goLast")->trigger();
            QString marker=reader.addPersonalBookmark("Repasar"), temporary=reader.addPersonalBookmark("Temporal",0);
            require(!marker.isEmpty() && reader.renamePersonalBookmark(marker,"Tema del examen") && reader.removePersonalBookmark(temporary),"personal bookmarks create rename and remove");
            reader.findChild<QAction*>("showPersonalBookmarksAction")->trigger(); auto marks=reader.findChild<QListWidget*>("personalBookmarks"); require(marks->count()==1 && marks->item(0)->text().contains("Página 3"),"personal bookmark page and name shown");
            require(canvas->pdf.note({80,650},"Síntesis de Cortázar"),"study annotation fixture");
            auto scope=reader.findChild<QComboBox*>("annotationScope"); scope->setCurrentIndex(1); scope->setCurrentIndex(0);
            auto list=reader.findChild<QListWidget*>("annotationList"); list->setCurrentRow(0);
            require(!reader.findChild<QPushButton*>("editAnnotationTags") && !reader.findChild<QComboBox*>("annotationTagFilter") && !reader.findChild<QComboBox*>("annotationExportGrouping"),"annotation tag controls removed");
            auto query=reader.findChild<QLineEdit*>("annotationSearch"); query->setText("cortazar"); require(list->count()==1,"annotation search ignores accents"); query->setText("SÍNTESIS"); require(list->count()==1,"annotation text search ignores case"); query->setText("inexistente"); require(list->count()==0,"annotation search filters unmatched entries"); query->clear();
            QString summaryPath=directory.path()+"/page-summary.md"; require(reader.exportAnnotationsTo(summaryPath),"export by page"); QFile summary(summaryPath); require(summary.open(QIODevice::ReadOnly),"read page summary"); auto text=QString::fromUtf8(summary.readAll()); require(text.contains("Página 3") && text.contains("Cortázar") && !text.contains("Etiqueta:"),"summary retains text and page references");
            reader.findChild<QAction*>("saveFileAction")->trigger(); reader.findChild<QAction*>("closeDocumentAction")->trigger(); require(!canvas->pdf.loaded(),"close reading tab"); reader.openDocument(readingPdf);
            require(canvas->pdf.pageIndex()==2 && canvas->mode==PageView::Single && qFuzzyCompare(canvas->scale,1.75),"reopen closed tab restores per-file page view and zoom");
            require(marks->count()==1 && marks->item(0)->text().contains("Tema del examen"),"personal bookmarks persist after closing tab");
            reader.findChild<QAction*>("goFirst")->trigger(); marks->itemClicked(marks->item(0)); require(canvas->pdf.pageIndex()==2,"personal bookmark navigates");
            require(marks->currentItem() && marks->currentItem()->data(Qt::UserRole+1).toString()==marker,"navigated personal bookmark remains selected");
            require(reader.findChild<QPushButton*>("addPersonalBookmarkButton")->text()=="Añadir","personal bookmark add button has a descriptive label");
            QTimer::singleShot(0,[&]{ if(auto dialog=qobject_cast<QInputDialog*>(app.activeModalWidget())) { dialog->setTextValue("Tema renombrado"); dialog->accept(); } });
            reader.findChild<QPushButton*>("renamePersonalBookmarkButton")->click();
            require(marks->currentItem() && marks->currentItem()->data(Qt::UserRole+2).toString()=="Tema renombrado","selected bookmark can be renamed after navigation");
            auto removable=reader.addPersonalBookmark("Borrar tras navegar",0);
            marks->setCurrentRow(1); marks->itemClicked(marks->currentItem()); reader.findChild<QPushButton*>("deletePersonalBookmarkButton")->click();
            require(marks->count()==1 && marks->item(0)->data(Qt::UserRole+1).toString()==marker,"selected bookmark can be deleted after navigation");
            reader.renamePersonalBookmark(marker,"Tema del examen"); reader.findChild<QAction*>("goLast")->trigger();
            reader.findChild<QAction*>("toggleAnnotations")->setChecked(true);
            if(!output.isEmpty()) { for(int pass=0;pass<4;++pass) { app.processEvents(); canvas->workers.waitForDone(); } reader.grab().save(output+"/study-tools.png"); }
            require(reader.saveSession(),"persist reading checkpoint");
            reader.findChild<QComboBox*>("viewMode")->setCurrentIndex(0); reader.findChild<QAction*>("goLast")->trigger(); app.processEvents();
            auto readingScroll=reader.findChild<QScrollArea*>(); int savedScroll=readingScroll->verticalScrollBar()->value(); require(savedScroll>0,"continuous reading offset fixture");
            reader.findChild<QAction*>("closeDocumentAction")->trigger(); reader.openDocument(readingPdf);
            require(canvas->pdf.pageIndex()==2 && canvas->mode==PageView::Continuous && readingScroll->verticalScrollBar()->value()==savedScroll,"continuous page and scroll offset restored after tab close");
            reader.findChild<QComboBox*>("viewMode")->setCurrentIndex(1); require(reader.saveSession(),"persist reading after view change");
            Window later; later.loadPath(readingPdf); PageView* reopened=nullptr; for(auto widget:later.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) reopened=page;
            require(reopened->pdf.pageIndex()==2 && qFuzzyCompare(reopened->scale,1.75) && later.findChild<QListWidget*>("personalBookmarks")->count()==1,"reading state and personal bookmarks survive new window");
        }
        {
            QTemporaryDir recoverySettings;
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,recoverySettings.path());
            {
                Window recovery; recovery.openDocument(fixture);
                require(recovery.saveSession(),"initial recovery checkpoint");
                QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
                QDir root(QFileInfo(settings.fileName()).absolutePath()+"/recovery");
                auto manifest=SessionStore::read(root);
                const auto backup=manifest["documents"].toArray()[0].toObject()["id"].toString()+".pdf";
                require(root.mkdir(backup),"block recovery file with a directory");
                PageView* page=nullptr;
                for(auto widget:recovery.findChildren<QWidget*>()) if(auto candidate=dynamic_cast<PageView*>(widget)) page=candidate;
                require(page && page->pdf.note({60,680},"Recovery failure test"),"dirty recovery fixture");
                require(!recovery.saveSession(),"failed recovery checkpoint is reported");
                QPointer<QMessageBox> warning=recovery.findChild<QMessageBox*>("importantWarning");
                require(warning && warning->isVisible() && warning->text().contains("recuperación"),"recovery failure shows a popup");
                warning->close();
                require(!recovery.saveSession() && (!warning || !warning->isVisible()),"automatic retries do not reopen a dismissed recovery warning");
                require(root.rmdir(backup) && recovery.saveSession(),"recovery resumes after storage is available");
            }
            QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,directory.path());
        }
        // The original fixture remains alive. Its checkpoint must not overwrite
        // the independent recovery fixtures during their nested password dialogs.
        window.findChild<QTimer*>("checkpointTimer")->stop();
        // Stop the periodic checkpoint too: slow runs can cross its 15 s tick
        // while the following independent recovery manifests are under test.
        for(auto timer:window.findChildren<QTimer*>(QString(),Qt::FindDirectChildrenOnly))
            if(timer->interval()==15000) timer->stop();
        QSettings sessionSettings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        QString sessionRoot=QFileInfo(sessionSettings.fileName()).absolutePath()+"/recovery";
        {
            QTemporaryDir recovery;
            const auto obsolete=recovery.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)+".pdf");
            const auto personal=recovery.filePath("lectura.pdf");
            require(QFile::copy(fixture,obsolete) && QFile::copy(fixture,personal),"recovery cleanup fixture");
            require(SessionStore::write(QDir(recovery.path()),{}) && QFile::exists(personal) && !QFile::exists(obsolete),
                "session cleanup removes obsolete backups and preserves unrelated PDFs");
        }
        auto sessionEntry=[](QString path) { return QJsonObject{{"path",path},{"id",QUuid::createUuid().toString(QUuid::WithoutBraces)}}; };
        auto writeManifest=[&](QJsonArray entries,int active,QString activeId=QString(),bool clean=false) {
            QDir().mkpath(sessionRoot); QFile file(sessionRoot+"/session.json"); require(file.open(QIODevice::WriteOnly),"write recovery regression manifest");
            auto bytes=QJsonDocument(QJsonObject{{"documents",entries},{"active",active},{"activeId",activeId},{"clean",clean}}).toJson(); require(file.write(bytes)==bytes.size(),"write complete regression manifest");
        };
        auto missing=sessionEntry(directory.path()+"/missing.pdf"), firstEntry=sessionEntry(fixture), secondEntry=sessionEntry(second);
        writeManifest({firstEntry,secondEntry},0,{},true);
        {
            Window restarted; restarted.restoreSession();
            require(restarted.findChild<QTabBar*>("documentTabs")->count()==0,"legacy clean session does not reopen previous documents");
        }
        {
            Window closing; closing.show(); closing.openDocument(fixture); closing.openDocument(second);
            PageView* closingView=nullptr;
            for(auto widget:closing.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) closingView=page;
            require(closingView && closingView->pdf.note({60,650},"Unsaved close regression"),"create pending close edit");
            QTimer::singleShot(0,[]{ if(auto dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) dialog->button(QMessageBox::Cancel)->click(); });
            require(!closing.close() && closing.saveSession(),"cancelled close keeps checkpoint recovery active");
            require(SessionStore::read(QDir(sessionRoot))["documents"].toArray().size()==2,"cancelled close preserves open documents");
            QTimer::singleShot(0,[]{ if(auto dialog=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) dialog->button(QMessageBox::Discard)->click(); });
            require(closing.close() && closing.saveSession(),"normal close succeeds and ignores late checkpoints");
            auto closedSession=SessionStore::read(QDir(sessionRoot));
            require(closedSession["clean"].toBool() && closedSession["documents"].toArray().isEmpty(),"normal close clears document list");
            Window restarted; restarted.restoreSession();
            require(restarted.findChild<QTabBar*>("documentTabs")->count()==0,"normal restart opens without old tabs");
            restarted.openDocument(fixture);
            require(restarted.findChild<QTabBar*>("documentTabs")->count()==1,"explicitly requested document still opens after clean exit");
        }
        writeManifest({missing,firstEntry,secondEntry},1);
        {
            Window restored; restored.restoreSession(); auto tabs=restored.findChild<QTabBar*>("documentTabs");
            require(tabs->count()==2 && tabs->currentIndex()==0,"legacy active tab maps around missing file");
        }
        writeManifest({missing,firstEntry,secondEntry},1,secondEntry["id"].toString());
        {
            Window restored; restored.restoreSession(); auto tabs=restored.findChild<QTabBar*>("documentTabs");
            require(tabs->count()==2 && tabs->currentIndex()==1,"stable document identity restores active tab");
        }
        QString pendingName=firstEntry["id"].toString()+".pdf";
        QString encryptedFixture=QFileInfo(QString::fromUtf8(__FILE__)).absolutePath()+"/data/recovery-encrypted.pdf";
        require(QFile::copy(encryptedFixture,sessionRoot+"/"+pendingName),"copy encrypted recovery fixture");
        auto pending=firstEntry; pending["backup"]=pendingName; writeManifest({pending,secondEntry},0,firstEntry["id"].toString());
        bool acceptPassword=false; int passwordPrompts=0;
        QTimer recoveryDialogs; recoveryDialogs.setInterval(10);
        QObject::connect(&recoveryDialogs,&QTimer::timeout,[&]{ for(auto widget:QApplication::topLevelWidgets()) {
            if(auto box=qobject_cast<QMessageBox*>(widget); box && box->isVisible() && box->standardButtons().testFlag(QMessageBox::Yes)) box->button(QMessageBox::Yes)->click();
            if(auto input=qobject_cast<QInputDialog*>(widget); input && input->isVisible()) { ++passwordPrompts; if(acceptPassword) { input->setTextValue("audit-test"); input->accept(); } else input->reject(); }
        } }); recoveryDialogs.start();
        {
            Window cancelled; cancelled.restoreSession();
            require(cancelled.findChild<QTabBar*>("documentTabs")->count()==1 && passwordPrompts==1,"password cancellation skips only pending document");
            require(cancelled.saveSession() && cancelled.saveSession(true),"checkpoints succeed after cancelled recovery");
            require(QFileInfo::exists(sessionRoot+"/"+pendingName),"cancelled recovery backup retained across checkpoints and clean exit");
            QFile manifestFile(sessionRoot+"/session.json"); require(manifestFile.open(QIODevice::ReadOnly),"read retained recovery manifest");
            bool pendingRetained=false; for(auto value:QJsonDocument::fromJson(manifestFile.readAll()).object()["documents"].toArray()) if(value.toObject()["backup"].toString()==pendingName) pendingRetained=true;
            require(pendingRetained,"pending recovery retained in manifest for retry");
        }
        acceptPassword=true;
        {
            Window retried; retried.restoreSession(); auto tabs=retried.findChild<QTabBar*>("documentTabs"); require(tabs->count()==1 && passwordPrompts==2,"pending encrypted recovery retried without reopening closed saved files");
            PageView* recoveredView=nullptr; for(auto widget:retried.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) recoveredView=page;
            require(recoveredView && recoveredView->pdf.dirty(),"retried recovery retains pending edits");
        }
        recoveryDialogs.stop();
        {
            QString largeAnnotations=directory.path()+"/large-annotations.pdf";
            { PdfDocument sample; require(sample.createSample(60),"large annotation fixture"); require(sample.note({60,650},"Primera página"),"first page note"); require(sample.setPage(59) && sample.note({60,650},"Última página") && sample.saveCopy(largeAnnotations),"last page note"); }
            Window annotated; annotated.show(); annotated.loadPath(largeAnnotations);
            PageView* canvas=nullptr; for(auto widget:annotated.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            auto list=annotated.findChild<QListWidget*>("annotationList"); auto panel=annotated.findChild<QAction*>("toggleAnnotations");
            panel->setChecked(true);
            auto waitForCount=[&](int count){ QElapsedTimer wait; wait.start(); while(list->count()!=count && wait.elapsed()<3000) { app.processEvents(); QThread::msleep(1); } return list->count()==count; };
            require(waitForCount(2) && list->item(1)->text().contains("Página 60"),"opening hidden panel loads annotations from whole large document");
            annotated.findChild<QComboBox*>("annotationTypeFilter")->setCurrentIndex(1);
            canvas->first=0; canvas->last=8; annotated.findChild<QAction*>("highlightAction")->trigger(); require(waitForCount(3),"large panel refreshes after highlight");
            annotated.findChild<QAction*>("undoAction")->trigger(); require(waitForCount(2),"large panel refreshes after undo");
            annotated.findChild<QAction*>("redoAction")->trigger(); require(waitForCount(3),"large panel refreshes after redo");
            panel->setChecked(false); annotated.findChild<QComboBox*>("annotationScope")->setCurrentIndex(1); panel->setChecked(true);
            require(list->count()==2,"page-only filter retains current page annotations");
            annotated.findChild<QComboBox*>("annotationScope")->setCurrentIndex(0); require(waitForCount(3),"document filter restores annotations from other pages");
            auto query=annotated.findChild<QLineEdit*>("annotationSearch"); query->setText("Última"); require(waitForCount(1),"filter by contents on another page");
            panel->setChecked(false); canvas->first=0; canvas->last=8; annotated.findChild<QAction*>("highlightAction")->trigger();
            require(query->text()=="Última","hidden-panel update retains annotation search");
            panel->setChecked(true); require(waitForCount(1) && list->item(0)->text().contains("Página 60"),"reopening panel restores searched contents");
        }
        {
            Window searching; PdfDocument fixture;
            require(fixture.createSample(12,"ALPHA study search") && fixture.saveCopy(directory.path()+"/search-edit.pdf"),"concurrent search fixture");
            searching.show(); searching.loadPath(directory.path()+"/search-edit.pdf");
            auto input=searching.findChild<QLineEdit*>("searchInput"); auto results=searching.findChild<QListWidget*>("searchResults");
            PageView* canvas=nullptr; for(auto widget:searching.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            require(canvas && input && results,"concurrent search controls");
            input->setText("ALPHA"); QMetaObject::invokeMethod(input,"returnPressed");
            // Queue the first page search behind an edit and change its revision before dispatch.
            { std::lock_guard guard(PdfDocument::apiMutex());
                app.processEvents();
                canvas->first=0; canvas->last=4; searching.findChild<QAction*>("highlightAction")->trigger();
            }
            QElapsedTimer wait; wait.start(); while(results->count()!=12 && wait.elapsed()<4000) { app.processEvents(); QThread::msleep(1); }
            require(results->count()==12,"editing during search does not omit any page");
            input->setText("missing"); QMetaObject::invokeMethod(input,"returnPressed");
            input->setText("study"); QMetaObject::invokeMethod(input,"returnPressed");
            wait.restart(); while(results->count()!=12 && wait.elapsed()<4000) { app.processEvents(); QThread::msleep(1); }
            require(results->count()==12,"cancelled searches cannot replace current results");
        }
        {
            // Exercise the real second-process IPC path while the reader is minimized.
            Window receiving; receiving.openDocument(fixture); receiving.showMaximized(); app.processEvents();
            require(receiving.isMaximized(),"external-opening fixture is maximized");
            receiving.showMinimized(); app.processEvents();
            require(receiving.isMinimized(),"external-opening fixture is minimized");
            instance.received=[&](const QStringList& paths){ receiving.openExternalDocuments(paths); };
            QProcess forwarded; forwarded.start(QCoreApplication::applicationFilePath(),QStringList{"--instance-client",instanceKey,second});
            QElapsedTimer wait; wait.start();
            auto tabs=receiving.findChild<QTabBar*>("documentTabs");
            while((forwarded.state()!=QProcess::NotRunning || tabs->count()!=2) && wait.elapsed()<8000) {
                app.processEvents(); if(forwarded.state()!=QProcess::NotRunning) forwarded.waitForFinished(10);
            }
            app.processEvents();
            require(forwarded.state()==QProcess::NotRunning && forwarded.exitCode()==0 && tabs->count()==2,"external process adds the PDF to the existing reader");
            require(receiving.isMaximized() && !receiving.isMinimized(),"external PDF restores the maximized window");
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") {
                auto hwnd=reinterpret_cast<HWND>(receiving.winId());
                require(IsZoomed(hwnd) && !IsIconic(hwnd),"external PDF restores the actual Windows maximized frame");
            }
#endif
            receiving.openExternalDocuments({fixture}); app.processEvents();
            require(receiving.isMaximized() && tabs->count()==2,"opening another PDF preserves a visible maximized window");
            receiving.showNormal(); receiving.resize(1100,720); app.processEvents(); auto normal=receiving.size();
            receiving.showMinimized(); app.processEvents(); receiving.openExternalDocuments({second}); app.processEvents();
            require(!receiving.isMinimized() && !receiving.isMaximized() && receiving.size()==normal,"external PDF restores a normal window without maximizing it");
            instance.received=[&](QStringList paths){ delivered=paths; };
        }
        {
            const QString contents="Comentario de prueba: Cortázar y acción.\nSegunda línea con <texto literal> y símbolos.\nEste comentario se lee sin modificar el PDF.";
            PdfDocument fixture; require(fixture.createSample(2) && fixture.note({60,680},contents),"popup fixture");
            const QString path=directory.path()+"/comment-popup.pdf"; require(fixture.saveCopy(path),"save popup fixture");
            Window reader; reader.show(); reader.openDocument(path); app.processEvents();
            PageView* canvas=nullptr; for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            auto modes=reader.findChild<QComboBox*>("viewMode"); auto area=reader.findChild<QScrollArea*>();
            require(canvas && modes && area,"popup controls");
            auto click=[&](QPointF position) {
                QMouseEvent event(QEvent::MouseButtonPress,position,canvas->mapToGlobal(position.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(canvas,&event);
            };
            for(int mode=0;mode<3;++mode) {
                modes->setCurrentIndex(mode); app.processEvents(); canvas->tool=PageView::Select;
                click(canvas->devicePoint(canvas->pdf.annotationRect(0).center()));
                auto popup=canvas->findChild<QFrame*>("commentPopup"); auto text=canvas->findChild<QTextEdit*>("commentContents");
                require(canvas->commentVisible() && text && text->toPlainText()==contents && text->isReadOnly(),"Select opens the existing comment in each view");
                auto visible=QRect(canvas->mapFrom(area->viewport(),QPoint()),area->viewport()->size()).intersected(canvas->activeRect().toAlignedRect());
                require(popup && visible.contains(popup->geometry()),"comment popup stays within the visible page");
                require(!canvas->pdf.dirty() && canvas->pdf.annotationCount()==1,"reading a comment does not modify or duplicate it");
                QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier); QApplication::sendEvent(text,&escape);
                require(!canvas->commentVisible(),"Escape closes the comment popup");
                canvas->tool=PageView::Note;
                bool dialogOpened=false; QTimer guard; guard.setSingleShot(true);
                QObject::connect(&guard,&QTimer::timeout,[&]{ if(auto dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) { dialogOpened=true; dialog->reject(); } });
                guard.start(0); click(canvas->devicePoint(canvas->pdf.annotationRect(0).center())); guard.stop();
                require(!dialogOpened && canvas->commentVisible() && canvas->pdf.annotationCount()==1,"Comment tool opens a note instead of creating another one");
                text->setFocus(); QKeyEvent select(QEvent::KeyPress,Qt::Key_A,Qt::ControlModifier); QApplication::sendEvent(text,&select);
                QKeyEvent copy(QEvent::KeyPress,Qt::Key_C,Qt::ControlModifier); QApplication::sendEvent(text,&copy);
                require(QApplication::clipboard()->text()==contents,"popup text supports select-all and copy");
                if(!output.isEmpty()) {
                    for(int pass=0;pass<3;++pass) { app.processEvents(); canvas->workers.waitForDone(); }
                    reader.grab().save(output+QString("/comment-popup-mode-%1.png").arg(mode));
                }
                reader.findChild<QToolButton*>("closeCommentPopup")->click(); require(!canvas->commentVisible(),"close button dismisses comment");
            }
            modes->setCurrentIndex(0); canvas->tool=PageView::Select;
            click(canvas->devicePoint(canvas->pdf.annotationRect(0).center()));
            auto popupDark=reader.findChild<QAction*>("darkModeAction"); if(!popupDark->isChecked()) popupDark->trigger(); app.processEvents();
            require(canvas->darkMode && canvas->commentVisible(),"comment remains available in dark mode");
            if(!output.isEmpty()) reader.grab().save(output+"/comment-popup-dark.png");
            QMouseEvent outside(QEvent::MouseButtonPress,QPointF(4,4),reader.mapToGlobal(QPoint(4,4)),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(reader.findChild<QToolBar*>("mainToolbar"),&outside);
            require(!canvas->commentVisible(),"click outside the popup dismisses it");
            if(popupDark->isChecked()) popupDark->trigger();
        }
        {
            PdfDocument fixture; require(fixture.createSample(3) && fixture.note({70,650},"Mover comentario"),"drag comment fixture");
            QString path=directory.path()+"/drag-comment.pdf"; require(fixture.saveCopy(path),"save drag fixture");
            Window reader; reader.openDocument(path); reader.show(); app.processEvents();
            PageView* canvas=nullptr; for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            auto modes=reader.findChild<QComboBox*>("viewMode"); auto number=reader.findChild<QSpinBox*>("pageNumber");
            require(number && number->maximum()==3 && number->value()==1,"page field reflects document bounds");
            auto pageInput=number->findChild<QLineEdit*>(); pageInput->setFocus(); pageInput->selectAll(); pageInput->setText("3");
            QKeyEvent pageEnter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier); QApplication::sendEvent(pageInput,&pageEnter);
            require(canvas->pdf.pageIndex()==2 && number->value()==3,"typing a page and Enter navigates directly"); number->setValue(1);
            for(int mode=0;mode<3;++mode) { modes->setCurrentIndex(mode); number->setValue(3); app.processEvents(); require(canvas->pdf.pageIndex()==2 && number->value()==3,"page field navigates in each view mode"); number->setValue(1); }
            modes->setCurrentIndex(2); app.processEvents(); canvas->tool=PageView::Select;
            auto start=canvas->devicePoint(canvas->pdf.annotationRect(0).center()); auto end=canvas->pageRects[1].center();
            QMouseEvent press(QEvent::MouseButtonPress,start,canvas->mapToGlobal(start.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(canvas,&press);
            QMouseEvent move(QEvent::MouseMove,end,canvas->mapToGlobal(end.toPoint()),Qt::NoButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(canvas,&move);
            require(canvas->annotationDragging() && !canvas->commentVisible(),"comment drag hides its popup");
            QMouseEvent release(QEvent::MouseButtonRelease,end,canvas->mapToGlobal(end.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(canvas,&release);
            require(canvas->pdf.pageIndex()==1 && canvas->pdf.annotationContents(0)=="Mover comentario" && number->value()==2,"Select drops comment on another page and updates page field");
            require(canvas->pdf.undo() && canvas->pdf.setPage(0) && canvas->pdf.annotationCount()==1,"drag transfer undoes as one edit");
            modes->setCurrentIndex(0); number->setValue(1); app.processEvents();
            start=canvas->devicePoint(canvas->pdf.annotationRect(0).center()); end=canvas->pageRects[2].center();
            QMouseEvent continuousPress(QEvent::MouseButtonPress,start,canvas->mapToGlobal(start.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(canvas,&continuousPress);
            QMouseEvent continuousMove(QEvent::MouseMove,end,canvas->mapToGlobal(end.toPoint()),Qt::NoButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(canvas,&continuousMove);
            canvas->activate(2);
            QMouseEvent continuousRelease(QEvent::MouseButtonRelease,end,canvas->mapToGlobal(end.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(canvas,&continuousRelease);
            require(canvas->pdf.pageIndex()==2 && canvas->pdf.annotationContents(0)=="Mover comentario","continuous drag survives active page change while scrolling");
            require(canvas->pdf.undo() && canvas->pdf.setPage(0),"undo continuous drag");
            auto find=reader.findChild<QAction*>("focusSearch"); require(find->shortcut()==QKeySequence("Ctrl+B") && find->property("defaultShortcuts").toString()=="Ctrl+B","Spanish search shortcut and restored default");
            auto search=reader.findChild<QAction*>("searchAction"); search->setChecked(false); canvas->setFocus();
            QKeyEvent searchKey(QEvent::KeyPress,Qt::Key_B,Qt::ControlModifier); QApplication::sendEvent(canvas,&searchKey); require(search->isChecked(),"Ctrl+B opens search panel");
            reader.openDocument(directory.path()+"/ui.pdf"); app.processEvents(); auto tabs=reader.findChild<QTabBar*>("documentTabs"); require(tabs->count()==2,"middle close fixture has two documents");
            search->setChecked(false); canvas->setFocus();
            auto scroller=reader.findChild<QScrollArea*>();
            for(auto bar:{scroller->verticalScrollBar(),scroller->horizontalScrollBar()}) {
                bar->setRange(0,2000); bar->setPageStep(600); bar->setSingleStep(20); bar->setValue(1000);
            }
            for(auto key:{Qt::Key_Down,Qt::Key_Up,Qt::Key_Right,Qt::Key_Left}) {
                const bool horizontal=key==Qt::Key_Right || key==Qt::Key_Left;
                auto bar=horizontal ? scroller->horizontalScrollBar() : scroller->verticalScrollBar();
                int before=bar->value();
                QKeyEvent pan(QEvent::KeyPress,key,Qt::ControlModifier); QApplication::sendEvent(canvas,&pan);
                require(std::abs(bar->value()-before)>bar->singleStep(),"Ctrl arrow pans faster than one step");
                require((bar->value()>before)==(key==Qt::Key_Down || key==Qt::Key_Right),"Ctrl arrow pan direction");
            }
            auto documentBar=static_cast<DocumentTabBar*>(tabs);
            auto detachHandler=documentBar->detachRequested;
            int detached=-1; documentBar->detachRequested=[&](int index,QPoint){ detached=index; };
            auto dragPoint=tabs->tabRect(1).center(); auto outside=QPoint(dragPoint.x(),tabs->height()+60);
            QMouseEvent dragDown(QEvent::MouseButtonPress,dragPoint,tabs->mapToGlobal(dragPoint),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(tabs,&dragDown);
            QMouseEvent dragUp(QEvent::MouseButtonRelease,outside,tabs->mapToGlobal(outside),Qt::LeftButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(tabs,&dragUp);
            require(detached==1 && tabs->count()==2,"drag outside requests detachment without prematurely closing tab");
            documentBar->detachRequested=detachHandler;
            auto point=tabs->tabRect(1).center();
            QMouseEvent down(QEvent::MouseButtonPress,point,tabs->mapToGlobal(point),Qt::MiddleButton,Qt::MiddleButton,Qt::NoModifier); QApplication::sendEvent(tabs,&down);
            QMouseEvent up(QEvent::MouseButtonRelease,point,tabs->mapToGlobal(point),Qt::MiddleButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(tabs,&up);
            require(tabs->count()==1,"middle button closes document tab");
            require(canvas->pdf.note({100,500},"Sin guardar"),"unsaved middle close fixture");
            reader.openDocument(directory.path()+"/ui.pdf"); app.processEvents(); require(tabs->count()==2,"unsaved tab remains alongside second document");
            QTimer dismiss; bool prompted=false; QObject::connect(&dismiss,&QTimer::timeout,[&]{ for(auto widget:QApplication::topLevelWidgets()) if(auto box=qobject_cast<QMessageBox*>(widget)) if(auto cancel=box->button(QMessageBox::Cancel)) { prompted=true; cancel->click(); } }); dismiss.start(0);
            point=tabs->tabRect(0).center(); QMouseEvent dirtyDown(QEvent::MouseButtonPress,point,tabs->mapToGlobal(point),Qt::MiddleButton,Qt::MiddleButton,Qt::NoModifier); QApplication::sendEvent(tabs,&dirtyDown);
            QMouseEvent dirtyUp(QEvent::MouseButtonRelease,point,tabs->mapToGlobal(point),Qt::MiddleButton,Qt::NoButton,Qt::NoModifier); QApplication::sendEvent(tabs,&dirtyUp); dismiss.stop();
            require(prompted && tabs->count()==2 && tabs->currentIndex()==1 && !canvas->pdf.dirty(),"Cancel retains unsaved tab without activating it");
            prompted=false;
            QObject::disconnect(&dismiss,nullptr,nullptr,nullptr);
            QObject::connect(&dismiss,&QTimer::timeout,[&]{
                if(auto box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    if(auto discard=box->button(QMessageBox::Discard)) { prompted=true; discard->click(); }
            });
            dismiss.start(0);
            QApplication::sendEvent(tabs,&dirtyDown); QApplication::sendEvent(tabs,&dirtyUp);
            dismiss.stop();
            require(prompted && tabs->count()==1 && tabs->currentIndex()==0 && tabs->tabText(0)=="ui.pdf" && !canvas->pdf.dirty(),
                    "closing inactive tab retains the visible document");
        }
        {
            PdfDocument fixture; require(fixture.createSample(2,"Neutral markup example"),"underline UI fixture"); QString path=directory.path()+"/underline-ui.pdf"; require(fixture.saveCopy(path),"save underline UI fixture");
            Window reader; reader.openDocument(path); reader.show(); app.processEvents();
            PageView* canvas=nullptr; for(auto widget:reader.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) canvas=page;
            auto tools=reader.findChild<QToolBar*>("editingTools"); auto underline=reader.findChild<QAction*>("underlineAction"); auto highlight=reader.findChild<QAction*>("highlightAction");
            require(tools->actions().indexOf(underline)==tools->actions().indexOf(highlight)+1,"underline follows highlight in toolbar");
            auto colors=reader.findChild<QComboBox*>("underlineColor"); auto width=reader.findChild<QDoubleSpinBox*>("underlineWidth");
            require(colors && width,"underline has color and width controls"); colors->setCurrentIndex(2); width->setValue(4);
            auto indicator=[&](QAction* action,QColor color){ auto image=action->icon().pixmap(24,24).toImage(); int pixels=0; for(int y=21;y<image.height();++y) for(int x=0;x<image.width();++x) { auto actual=image.pixelColor(x,y); if(actual.alpha()>150 && std::abs(actual.red()-color.red())<5 && std::abs(actual.green()-color.green())<5 && std::abs(actual.blue()-color.blue())<5) ++pixels; } return pixels>10; };
            require(indicator(underline,colors->currentData().value<QColor>()),"underline icon shows selected color");
            for(const auto& pair:QList<QPair<QString,QString>>{{"highlightColor","highlightAction"},{"penColor","editTool3"}}) { auto combo=reader.findChild<QComboBox*>(pair.first); combo->setCurrentIndex(3); require(indicator(reader.findChild<QAction*>(pair.second),combo->currentData().value<QColor>()),"drawing icon follows selected color"); }
            canvas->first=0; canvas->last=6; underline->trigger();
            require(canvas->pdf.annotationType(0)==FPDF_ANNOT_UNDERLINE && canvas->pdf.copyAnnotation(0).strokeWidth==4 && canvas->pdf.annotationColor(0).rgb()==QColor("#cc2244").rgb(),"toolbar creates underline with selected settings");
            reader.findChild<QAction*>("toggleAnnotations")->setChecked(true); reader.findChild<QComboBox*>("annotationTypeFilter")->setCurrentIndex(6); app.processEvents();
            auto list=reader.findChild<QListWidget*>("annotationList"); require(list->count()==1 && list->item(0)->data(Qt::UserRole+2).toString().startsWith("<b>Página 1 · Subrayado</b>"),"annotation page and type are bold");
            list->setCurrentRow(0); bool formatted=false; QTimer formatDialog;
            QObject::connect(&formatDialog,&QTimer::timeout,[&]{ if(auto dialog=reader.findChild<QDialog*>("underlineFormatDialog")) { dialog->findChild<QDoubleSpinBox*>("underlineFormatWidth")->setValue(5); formatted=true; dialog->accept(); } }); formatDialog.start(0);
            QTimer::singleShot(0,[&]{
                auto menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
                require(menu && menu->actions().size()==3 && menu->actions().first()->text()=="Editar"
                    && menu->actions()[1]->text()=="Color" && menu->actions()[2]->text()=="Borrar","annotation editing actions are available on right click");
                menu->close(); menu->actions().first()->trigger();
            });
            const auto point=list->visualItemRect(list->item(0)).center();
            QContextMenuEvent contextEvent(QContextMenuEvent::Mouse,point,list->viewport()->mapToGlobal(point));
            QApplication::sendEvent(list->viewport(),&contextEvent);
            formatDialog.stop();
            require(formatted && canvas->pdf.copyAnnotation(0).strokeWidth==5 && canvas->pdf.annotationContents(0).isEmpty(),"Edit modifies underline format without creating a comment body");
            if(!output.isEmpty()) { canvas->workers.waitForDone(); app.processEvents(); reader.grab().save(output+"/underline-and-annotations.png"); }
            canvas->first=8; canvas->last=14; highlight->trigger();
            require(canvas->pdf.ink({{10,10},{40,40}}),"ink panel fixture");
            canvas->tool=PageView::Select;
            const auto start=canvas->devicePoint({25,25}),end=canvas->devicePoint({95,125});
            QMouseEvent press(QEvent::MouseButtonPress,start,canvas->mapToGlobal(start.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(canvas,&press);
            QMouseEvent move(QEvent::MouseMove,end,canvas->mapToGlobal(end.toPoint()),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(canvas,&move);
            require(canvas->annotationDragging(),"selection grabs ink");
            QMouseEvent release(QEvent::MouseButtonRelease,end,canvas->mapToGlobal(end.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            QApplication::sendEvent(canvas,&release);
            require(canvas->pdf.annotationCount()==3 && canvas->pdf.drawingAt({25,25})==-1 && canvas->pdf.drawingAt({95,125})==2,"drag translates the same ink geometry");
            require(canvas->pdf.undo() && canvas->pdf.drawingAt({25,25})==2 && canvas->pdf.redo() && canvas->pdf.drawingAt({95,125})==2,"ink movement supports undo and redo");
            reader.findChild<QComboBox*>("annotationTypeFilter")->setCurrentIndex(1);
            auto editEntry=reader.findChild<QAction*>("editSelectedAnnotationAction");
            for(int index:{1,2}) {
                for(int row=0;row<list->count();++row)
                    if(list->item(row)->data(Qt::UserRole+1).toInt()==index) list->setCurrentRow(row);
                require(list->currentItem() && list->currentItem()->data(Qt::UserRole+1).toInt()==index &&
                        !editEntry->isEnabled(),"drawing selection disables edit action");
                bool openedEditor=false;
                QTimer closeEditor; closeEditor.setSingleShot(true);
                QObject::connect(&closeEditor,&QTimer::timeout,[&]{
                    if(auto dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) { openedEditor=true; dialog->reject(); }
                });
                closeEditor.start(0);
                list->itemActivated(list->currentItem());
                closeEditor.stop();
                require(!openedEditor,"activating drawing leaves text editor closed");
            }

            reader.findChild<QAction*>("saveFileAction")->trigger(); require(reader.saveSession(true),"save underline reading session");
            Window next; next.restoreSession(); PageView* nextCanvas=nullptr; for(auto widget:next.findChildren<QWidget*>()) if(auto page=dynamic_cast<PageView*>(widget)) nextCanvas=page;
            require(next.findChild<QTabBar*>("documentTabs")->count()==0 && next.findChild<QComboBox*>("annotationTypeFilter")->currentIndex()==0,"clean exit starts without old files or document filters");
            require(nextCanvas->underlineWidth==4 && nextCanvas->underlineColor.rgb()==QColor("#cc2244").rgb(),"underline settings persist across windows");
        }
        {
            class StartupWindow : public Window { public: int shows=0; bool firstMaximized=false,firstMinimized=false; protected: void showEvent(QShowEvent* event) override { if(shows++==0) { firstMaximized=isMaximized(); firstMinimized=isMinimized(); } Window::showEvent(event); } };
            QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("window/state",int(Qt::WindowMaximized|Qt::WindowMinimized));
            StartupWindow reader; require(reader.shows==0 && !reader.isVisible(),"startup construction does not show a preliminary window"); reader.restoreWindow(); app.processEvents();
            require(reader.shows==1 && reader.firstMaximized && !reader.firstMinimized,"first visible startup frame has restored maximized state");
            settings.setValue("window/state",0);
        }
        if(QApplication::platformName()=="windows") {
            QPixmap sample(440,76); sample.fill(Qt::white);
            QPainter painter(&sample); painter.setPen(Qt::black); painter.setFont(gpdfUiFont()); painter.drawText(8,26,"C S P 1 2 — Copia de texto permitida: Sí · 125%");
            auto bold=gpdfUiFont(); bold.setBold(true); painter.setFont(bold); painter.drawText(8,56,"Página 12 · Propiedades · C S P 1 2"); painter.end();
            auto image=sample.toImage(); int colored=0,smoothed=0;
            for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x) { auto c=image.pixelColor(x,y); if(std::max({c.red(),c.green(),c.blue()})-std::min({c.red(),c.green(),c.blue()})>1) ++colored; if(c.red()>0 && c.red()<255 && c.red()==c.green() && c.red()==c.blue()) ++smoothed; }
            const bool grayscale=gpdfUiFont().styleStrategy() & QFont::NoSubpixelAntialias;
            if(grayscale && qgetenv("QT_QPA_PLATFORM").contains("fontengine=gdi")) require(colored==0 && smoothed>100,"Inter renders normal and bold text with grayscale smoothing and no colored fringes");
            else require(colored+smoothed>100,"Inter renders normal and bold text with smoothing");
            std::cout << "Inter rendering: colored=" << colored << " grayscale=" << smoothed << '\n';
            if(!output.isEmpty()) sample.save(output+(grayscale ? "/inter-grayscale.png" : "/inter-subpixel.png"));
        }
        std::cout << "PASS: three view modes, scroll, paired navigation, correct-page annotations, editing and deletion.\n";
        return 0;
    } catch(const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}

