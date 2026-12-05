#pragma once
#include "PageView.h"
#include "AnnotationExport.h"
#include "SessionStore.h"
#include "DocumentTransfer.h"
#include "NativeScrollCursor.h"
#include "UpdateManager.h"
#include "OcrService.h"
#include "Workbench.h"
#include "WelcomeDialog.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QCollator>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>

class Window : public QMainWindow {
    friend struct WindowTransferTest;
    static constexpr double minZoom = 0.10;
    static constexpr double maxZoom = 5.0;
public:
    explicit Window(QString recoveryDirectory={}):recoveryDirectoryOverride(std::move(recoveryDirectory)) {
        installUiTranslations();
        setWindowTitle("GPDF"); resize(1280,850);
        setAcceptDrops(true);
        view = new PageView(pdf);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(view,&QWidget::customContextMenuRequested,this,[this](QPoint position){
            if(!pdf.loaded() || view->first<0 || view->last<0 || view->pageAt(position)!=pdf.pageIndex()
               || pdf.selectionText(view->first,view->last).isEmpty()) return;
            view->setFocus();
            QMenu menu(this); menu.setObjectName("selectionContextMenu");
            menu.addAction(findChild<QAction*>("highlightAction"));
            menu.addAction(findChild<QAction*>("secondaryHighlightAction"));
            menu.addAction(findChild<QAction*>("underlineAction"));
            menu.addSeparator();
            menu.addAction(findChild<QAction*>("copyAction"));
            menu.exec(view->mapToGlobal(position));
        });
        scroll = new QScrollArea;
        scroll->setWidget(view); scroll->setAlignment(Qt::AlignHCenter);
        scroll->setStyleSheet("QScrollArea { background: #e9edf2; border: 0; }");
        fileDropHint=new QLabel(this);
        fileDropHint->setObjectName("fileDropHint");
        fileDropHint->setAttribute(Qt::WA_TransparentForMouseEvents);
        fileDropHint->setStyleSheet("QLabel#fileDropHint { background: #e8f2ff; color: #173b66; border: 2px solid #4a83c5; border-radius: 10px; padding: 12px 20px; font-weight: bold; }");
        fileDropHint->hide();
        fileDropOutline=new QFrame(this);
        fileDropOutline->setObjectName("fileDropOutline");
        fileDropOutline->setAttribute(Qt::WA_TransparentForMouseEvents);
        fileDropOutline->setStyleSheet("QFrame#fileDropOutline { background: rgba(59,130,246,20); border: 2px solid #3b82f6; border-radius: 4px; }");
        fileDropOutline->hide();
        annotations = new QListWidget; annotations->setObjectName("annotationList");
        annotations->setMinimumWidth(220); annotations->setWordWrap(true);
        annotations->setItemDelegate(new SearchResultDelegate(annotations,Qt::UserRole+2));
        annotations->setProperty("suppressHoverHelp",true);
        auto panel=new QWidget;
        panel->setObjectName("annotationsPanel");
        panel->setAutoFillBackground(true);
        auto panelLayout=new QVBoxLayout(panel);
        panelLayout->setContentsMargins(8,8,8,8);
        panelLayout->addWidget(new QLabel(gpdfTr("Anotaciones")));
        auto filterRow=new QHBoxLayout; filterRow->addWidget(new QLabel(gpdfTr("Filtro:")));
        annotationTypeFilter=new ViewModeCombo; annotationTypeFilter->setObjectName("annotationTypeFilter");
        annotationTypeFilter->addItems({gpdfTr("Predeterminado"),gpdfTr("Todas las anotaciones"),gpdfTr("Comentarios"),gpdfTr("Textos"),gpdfTr("Lápiz"),gpdfTr("Resaltado"),gpdfTr("Subrayado")});
        filterRow->addWidget(annotationTypeFilter,1); panelLayout->addLayout(filterRow);
        connect(annotationTypeFilter,&QComboBox::currentIndexChanged,[this]{ refreshPanel(); });
        annotationScope=new ViewModeCombo; annotationScope->setObjectName("annotationScope");
        annotationScope->addItems({gpdfTr("Todo el documento"),gpdfTr("Página actual")}); panelLayout->addWidget(annotationScope);
        connect(annotationScope,&QComboBox::currentIndexChanged,[this]{ refreshPanel(); });
        annotationSearch=new QLineEdit; annotationSearch->setObjectName("annotationSearch"); annotationSearch->setPlaceholderText(gpdfTr("Buscar comentarios y textos…")); annotationSearch->setClearButtonEnabled(true); panelLayout->addWidget(annotationSearch);
        auto exportButton=new QPushButton(gpdfTr("Exportar anotaciones…")); exportButton->setObjectName("exportFromAnnotations");
        connect(exportButton,&QPushButton::clicked,this,[this]{ if(auto action=findChild<QAction*>("exportAnnotationsAction")) action->trigger(); });
        connect(annotationSearch,&QLineEdit::textChanged,this,[this]{ refreshPanel(); });
        panelLayout->addWidget(annotations);
        panelLayout->addWidget(exportButton);
        auto splitter = new QSplitter;
        // Paint container surfaces with the current palette instead of exposing
        // a native window background left over from the previous theme.
        splitter->setAutoFillBackground(true);
        navigationPanel=new QTabWidget; navigationPanel->setObjectName("navigationPanel"); navigationPanel->setMinimumWidth(240); navigationPanel->setMaximumWidth(280);
        thumbnails=new QListWidget; thumbnails->setObjectName("thumbnails"); thumbnails->setViewMode(QListView::IconMode); thumbnails->setFlow(QListView::TopToBottom); thumbnails->setWrapping(false); thumbnails->setIconSize(QSize(140,190)); thumbnails->setGridSize(QSize(160,220)); thumbnails->setResizeMode(QListView::Adjust); thumbnails->setMovement(QListView::Static); thumbnails->setDragDropMode(QAbstractItemView::NoDragDrop); thumbnails->setDragEnabled(false); thumbnails->setAcceptDrops(false);
        outline=new QTreeWidget; outline->setObjectName("documentBookmarks"); outline->setHeaderHidden(true);
        navigationPanel->addTab(thumbnails,gpdfTr("Miniaturas")); navigationPanel->addTab(outline,gpdfTr("Marcadores"));
        auto personalPanel=new QWidget; personalPanel->setObjectName("personalBookmarksPanel"); auto personalLayout=new QVBoxLayout(personalPanel); personalBookmarks=new QListWidget; personalBookmarks->setObjectName("personalBookmarks"); personalBookmarks->setWordWrap(true); personalLayout->addWidget(personalBookmarks);
        auto markButtons=new QHBoxLayout; auto addMark=new QPushButton(gpdfTr("Añadir")); addMark->setObjectName("addPersonalBookmarkButton"); auto renameMark=new QPushButton(gpdfTr("Renombrar")); renameMark->setObjectName("renamePersonalBookmarkButton"); auto deleteMark=new QPushButton(gpdfTr("Borrar")); deleteMark->setObjectName("deletePersonalBookmarkButton"); markButtons->addWidget(addMark); markButtons->addWidget(renameMark); markButtons->addWidget(deleteMark); personalLayout->addLayout(markButtons);
        navigationPanel->addTab(personalPanel,gpdfTr("Personales")); splitter->addWidget(navigationPanel); navigationPanel->hide();
        connect(personalBookmarks,&QListWidget::itemClicked,this,[this](QListWidgetItem* item){ personalBookmarks->setCurrentItem(item); jumpTo(item->data(Qt::UserRole).toInt()); });
        connect(addMark,&QPushButton::clicked,this,[this]{ promptPersonalBookmark(); });
        connect(renameMark,&QPushButton::clicked,this,[this]{ auto item=personalBookmarks->currentItem(); if(!item) return; QString id=item->data(Qt::UserRole+1).toString(),title=item->data(Qt::UserRole+2).toString(); bool ok=false; auto text=QInputDialog::getText(this,gpdfTr("Renombrar marcador"),gpdfTr("Nombre:"),QLineEdit::Normal,title,&ok); if(ok) renamePersonalBookmark(id,text); });
        connect(deleteMark,&QPushButton::clicked,this,[this]{ if(auto item=personalBookmarks->currentItem()) removePersonalBookmark(item->data(Qt::UserRole+1).toString()); });
        connect(thumbnails,&QListWidget::itemClicked,[this](QListWidgetItem* item){ jumpTo(thumbnails->row(item)); });
        connect(thumbnails,&QListWidget::currentRowChanged,this,[this](int row){ if(row>=0 && row!=pdf.pageIndex()) jumpTo(row); });
        connect(outline,&QTreeWidget::itemClicked,[this](QTreeWidgetItem* item,int){ if(item->data(0,Qt::UserRole).isValid()) jumpTo(item->data(0,Qt::UserRole).toInt()); });
        connect(thumbnails->verticalScrollBar(),&QScrollBar::valueChanged,[this]{ requestThumbnails(); });
        connect(navigationPanel,&QTabWidget::currentChanged,[this]{ requestThumbnails(); syncViewActions(); });
        searchPanel=new QWidget; searchPanel->setObjectName("searchPanel");
        searchPanel->setAutoFillBackground(true);
        searchPanel->setMinimumWidth(240);
        auto searchLayout=new QVBoxLayout(searchPanel); searchLayout->setContentsMargins(8,8,8,8);
        auto searchHeader=new QHBoxLayout;
        searchHeader->addWidget(new QLabel(gpdfTr("Buscar en el documento"))); searchHeader->addStretch();
        searchLayout->addLayout(searchHeader);
        searchInput=new QLineEdit; searchInput->setObjectName("searchInput"); searchInput->setPlaceholderText(gpdfTr("Texto a buscar…")); searchInput->setClearButtonEnabled(true);
        searchLayout->addWidget(searchInput);
        auto searchButton=new QPushButton(gpdfTr("Buscar")); searchButton->setObjectName("searchButton"); searchLayout->addWidget(searchButton);
        searchStatus=new QLabel; searchStatus->setObjectName("searchStatus"); searchStatus->setWordWrap(true); searchLayout->addWidget(searchStatus);
        searchResults=new QListWidget; searchResults->setObjectName("searchResults"); searchResults->setProperty("suppressHoverHelp",true); searchResults->setWordWrap(true); searchResults->setLayoutMode(QListView::Batched); searchResults->setBatchSize(64); searchResults->setItemDelegate(new SearchResultDelegate(searchResults)); searchLayout->addWidget(searchResults);
        searchTask=new QTimer(this); searchTask->setObjectName("searchTask"); searchTask->setSingleShot(true); searchTask->setInterval(0);
        searchDebounce=new QTimer(this); searchDebounce->setObjectName("searchDebounce"); searchDebounce->setSingleShot(true); searchDebounce->setInterval(600);
        connect(searchTask,&QTimer::timeout,[this]{ searchNextPage(); });
        connect(searchDebounce,&QTimer::timeout,[this]{ startSearch(); });
        connect(searchButton,&QPushButton::clicked,[this]{ startSearch(); });
        connect(searchInput,&QLineEdit::returnPressed,[this]{ auto action=findChild<QAction*>("searchEnterAction"); if(action && action->shortcuts().contains(QKeySequence(Qt::Key_Return))) searchEnter(); });
        connect(searchInput,&QLineEdit::textChanged,[this](const QString& text){
            if(text.trimmed().isEmpty()) { startSearch(); return; }
            ++searchGeneration; searchBusy=false; searchTask->stop(); pendingSearchNext=false; lastSearchRow=-1; searchDebounce->start();
        });
        connect(searchResults,&QListWidget::currentRowChanged,[this](int row){ showSearchResult(row); });
        connect(searchResults,&QListWidget::itemClicked,[this](QListWidgetItem* item){ showSearchResult(searchResults->row(item)); });
        splitter->addWidget(searchPanel); splitter->addWidget(scroll); splitter->addWidget(panel); splitter->setSizes({200,260,820,300});
        searchPanel->hide();
        setCentralWidget(splitter);
        documentToolbar=addToolBar(gpdfTr("Documentos")); documentToolbar->setObjectName("documentToolbar"); documentToolbar->setMovable(false); documentToolbar->setFloatable(false); documentToolbar->setContextMenuPolicy(Qt::PreventContextMenu);
        documentTabs=new DocumentTabBar; documentTabs->setObjectName("documentTabs"); documentTabs->setMovable(true); documentTabs->setElideMode(Qt::ElideRight); documentTabs->setUsesScrollButtons(true); documentTabs->setExpanding(false); documentTabs->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        documentTabs->setStyleSheet("QTabBar::tab { padding: 2px 8px; }");
        static_cast<DocumentTabBar*>(documentTabs)->detachRequested=[this](int index,QPoint position){ dropDocumentTab(index,position); };
        static_cast<DocumentTabBar*>(documentTabs)->dragMoved=[this](int index,QPoint,bool outside){ if(outside) updateDocumentDragFeedback(index,false); else clearDocumentDragFeedback(); };
        static_cast<DocumentTabBar*>(documentTabs)->dragFinished=[this]{ clearDocumentDragFeedback(); };
        documentToolbar->addWidget(documentTabs); documentToolbar->hide(); addToolBarBreak();
        connect(documentTabs,&QTabBar::tabMoved,this,[this](int from,int to){ moveDocument(from,to); });
        connect(documentTabs,&QTabBar::currentChanged,[this](int index){ if(!changingTabs && index>=0) switchDocument(index); });
        connect(documentTabs,&QTabBar::tabCloseRequested,this,[this](int index){
            if(index==activeDocument) closeDocument();
            else closeInactiveDocument(index);
        });
        auto toolbar=new ReaderToolBar(gpdfTr("Herramientas"),this);
        mainToolbar=toolbar; toolbar->setObjectName("mainToolbar"); toolbar->setMovable(false);
        addToolBar(Qt::TopToolBarArea,toolbar);
        toolbar->setContextMenuPolicy(Qt::PreventContextMenu);
        auto host=new QWidget; host->setObjectName("toolbarHost");
        host->setSizePolicy(QSizePolicy::MinimumExpanding,QSizePolicy::Preferred);
        auto toolbarLayout=new ReaderToolbarLayout(host); toolbarLayout->setContentsMargins(0,0,0,0); toolbarLayout->setSpacing(4);
        auto left=new QWidget; left->setObjectName("toolbarLeft");
        auto bar=new QToolBar; bar->setObjectName("centerTools"); bar->setMovable(false);
        toolbarLayout->addWidget(left,0,0); toolbarLayout->addWidget(bar,0,1,Qt::AlignCenter); toolbarLayout->setColumnStretch(1,1);
        auto right=new QWidget; right->setObjectName("toolbarRight"); auto rightLayout=new QHBoxLayout(right); rightLayout->setContentsMargins(0,0,0,0);
        toolbarLayout->addWidget(right,0,2); toolbar->addWidget(host);
        addToolBarBreak();
        ocrToolbar=addToolBar("OCR"); ocrToolbar->setObjectName("ocrToolbar");
        ocrToolbar->setMovable(false); ocrToolbar->setFloatable(false);
        ocrToolbar->setContextMenuPolicy(Qt::PreventContextMenu);
        auto ocrHost=new QWidget; auto ocrLayout=new QHBoxLayout(ocrHost);
        ocrHost->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
        ocrLayout->setContentsMargins(8,2,8,2); ocrLayout->setSpacing(8);
        ocrMessage=new QLabel; ocrMessage->setObjectName("ocrMessage");
        ocrMessage->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        ocrLayout->addWidget(ocrMessage,1);
        ocrApply=new QPushButton(ocrLabel("Aplicar OCR","Apply OCR")); ocrApply->setObjectName("ocrApply");
        ocrCancel=new QPushButton(ocrLabel("Ahora no","Not now")); ocrCancel->setObjectName("ocrCancel");
        ocrLayout->addWidget(ocrApply); ocrLayout->addWidget(ocrCancel);
        ocrToolbar->addWidget(ocrHost); ocrToolbar->hide();
        connect(ocrApply,&QPushButton::clicked,this,[this]{ beginDocumentOcr(); });
        connect(ocrCancel,&QPushButton::clicked,this,[this]{ cancelDocumentOcr(); });
        auto action = [bar](QString title, auto handler){ auto a=bar->addAction(title); if(title=="‹" || title=="›" || title=="−" || title=="+") bar->widgetForAction(a)->setProperty("suppressHoverHelp",true); QObject::connect(a,&QAction::triggered,handler); return a; };
        auto separator=[](const QString& name){
            auto line=new QFrame; line->setObjectName(name);
            line->setFrameShape(QFrame::VLine); line->setFrameShadow(QFrame::Plain);
            line->setFixedHeight(22); line->setStyleSheet("color: #b8bec6;"); return line;
        };
        viewMode=new IconViewModeCombo; viewMode->setObjectName("viewMode");
        viewMode->addItems({gpdfTr("Vista continua"),gpdfTr("Página individual"),gpdfTr("Dos páginas")});
        viewMode->setIconSize(QSize(20,20)); viewMode->setFixedWidth(46);
        viewMode->setAccessibleName(gpdfTr("Vista del documento"));
        for(int i=0;i<viewMode->count();++i) viewMode->setItemIcon(i,QIcon(new GpdfToolIcon(10+i)));
        viewMode->setToolTip(viewMode->currentText()); bar->addWidget(viewMode);
        connect(viewMode,&QComboBox::currentIndexChanged,this,[this]{ viewMode->setToolTip(viewMode->currentText()); });
        connect(viewMode,&QComboBox::currentIndexChanged,[this](int index){ changeMode(PageView::Mode(index)); });
        connect(viewMode,&QComboBox::activated,this,[this]{ view->setFocus(Qt::OtherFocusReason); });
        bar->addSeparator();
        action("‹",[this]{ page(-1); });
        auto pageIndicator=new QWidget; auto pageLayout=new QHBoxLayout(pageIndicator); pageLayout->setContentsMargins(0,0,0,0); pageLayout->setSpacing(3);
        pageNumber=new QSpinBox; pageNumber->setObjectName("pageNumber"); pageNumber->setRange(1,1); pageNumber->setButtonSymbols(QAbstractSpinBox::NoButtons); pageNumber->setAlignment(Qt::AlignCenter); pageNumber->setFixedWidth(54); pageNumber->setKeyboardTracking(false); pageNumber->setProperty("suppressHoverHelp",true); pageNumber->setAccessibleName(gpdfTr("Página actual")); pageNumber->setEnabled(false);
        pageLabel=new QLabel("/ 0  "); pageLabel->setObjectName("pageTotal"); pageLabel->setMinimumWidth(pageLabel->sizeHint().width()); pageLayout->addWidget(pageNumber); pageLayout->addWidget(pageLabel); bar->addWidget(pageIndicator);
        connect(pageNumber,&QSpinBox::valueChanged,[this](int value){ jumpTo(value-1); QSignalBlocker blocker(pageNumber); pageNumber->setValue(pdf.loaded() ? pdf.pageIndex()+1 : 1); });
        action("›",[this]{ page(1); });
        bar->addSeparator();
        action("−",[this]{ zoom(-0.10); });
        zoomPercent=new QSpinBox; zoomPercent->setObjectName("zoomPercent");
        zoomPercent->setRange(1,10000); zoomPercent->setSuffix("%"); zoomPercent->setSingleStep(10);
        zoomPercent->setButtonSymbols(QAbstractSpinBox::NoButtons);
        zoomPercent->setAlignment(Qt::AlignCenter); zoomPercent->setFixedWidth(72);
        zoomPercent->setKeyboardTracking(false); zoomPercent->setValue(int(std::lround(view->scale*100)));
        zoomPercent->setProperty("suppressHoverHelp",true);
        bar->addWidget(zoomPercent);
        connect(zoomPercent,&QSpinBox::valueChanged,[this](int value){ setZoom(value/100.0); });
        action("+",[this]{ zoom(0.10); });
        bar->addSeparator();
        auto rotate=action(gpdfTr("Girar 90° a la derecha"),[this]{ rotateView((view->rotation+1)%4); });
        rotate->setObjectName("rotateClockwiseAction");
        rotate->setIcon(QIcon(new GpdfToolIcon(6)));
        rotate->setShortcut(QKeySequence("Ctrl+R")); addAction(rotate);
        auto rotateButton=qobject_cast<QToolButton*>(bar->widgetForAction(rotate));
        rotateButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        rotateButton->setAccessibleName(rotate->text());
        ocrOfferSeparator=bar->addSeparator();
        ocrOfferAction=action("OCR",[this]{ beginDocumentOcr(); });
        ocrOfferAction->setObjectName("ocrOfferAction");
        ocrOfferAction->setToolTip(ocrLabel("Este PDF parece contener páginas escaneadas. Aplicar OCR permitirá buscar y seleccionar su texto.","This PDF appears to contain scanned pages. Apply OCR to search and select their text."));
        auto ocrButton=qobject_cast<QToolButton*>(bar->widgetForAction(ocrOfferAction));
        ocrButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
        ocrButton->setAccessibleName(ocrLabel("Aplicar OCR","Apply OCR"));
        ocrOfferAction->setVisible(false);
        ocrOfferSeparator->setVisible(false);
        searchAction=new QAction(gpdfTr("Búsqueda"),this); addAction(searchAction);
        searchAction->setObjectName("searchAction"); searchAction->setCheckable(true);
        searchAction->setIcon(QIcon(new GpdfToolIcon(8)));
        auto searchToggle=new QToolButton; searchToggle->setDefaultAction(searchAction);
        searchToggle->setObjectName("searchToggle");
        searchToggle->setToolButtonStyle(Qt::ToolButtonIconOnly); searchToggle->setIconSize(QSize(24,24)); searchToggle->setAccessibleName(searchAction->text());
        auto searchSeparator=separator("searchToolsSeparator");
        auto leftLayout=new ReaderToolbarLeftLayout(left,toolbar,searchToggle,searchSeparator);
        leftLayout->setContentsMargins(0,0,0,0);
        leftLayout->addWidget(searchToggle,0,Qt::AlignLeft);
        leftLayout->addWidget(searchSeparator);
        searchAction->setToolTip(gpdfTr("Buscar texto"));
        auto focusSearch=new QAction(this); focusSearch->setObjectName("focusSearch");
        focusSearch->setShortcut(QKeySequence("Ctrl+B")); addAction(focusSearch);
        focusSearch->setCheckable(true);
        connect(searchAction,&QAction::toggled,focusSearch,&QAction::setChecked);
        connect(searchAction,&QAction::toggled,this,[this]{ syncViewActions(); });
        connect(focusSearch,&QAction::triggered,[this]{ searchAction->setChecked(!searchAction->isChecked()); if(searchAction->isChecked()) { searchInput->setFocus(); searchInput->selectAll(); } else view->setFocus(); });
        connect(searchAction,&QAction::toggled,[this](bool visible){
            searchPanel->setVisible(visible);
            if(visible) { searchInput->setFocus(); searchInput->selectAll(); }
            else { view->searchPage=-1; view->searchRects.clear(); view->update(); }
        });
        auto editingTools=new QToolBar; editingTools->setObjectName("editingTools"); editingTools->setMovable(false); editingTools->setToolButtonStyle(Qt::ToolButtonIconOnly); editingTools->setIconSize(QSize(24,24));
        leftLayout->addWidget(editingTools);
        auto editingAction=[editingTools](QString title,auto handler){ auto a=editingTools->addAction(title); QObject::connect(a,&QAction::triggered,handler); return a; };
        auto group = new QActionGroup(this);
        const QStringList labels{gpdfTr("Seleccionar"),gpdfTr("Comentario"),gpdfTr("Texto"),gpdfTr("Lápiz")};
        for(int i=0;i<labels.size();++i) {
            auto a=editingAction(labels[i],[this,i]{ if(!view->finishText()) return; view->tool=PageView::Tool(i); view->resetSelection(); view->update(); });
            a->setObjectName(QString("editTool%1").arg(i)); a->setIcon(QIcon(new GpdfToolIcon(i))); a->setShortcut(QKeySequence(Qt::Key_F1+i)); addAction(a);
            a->setCheckable(true); group->addAction(a); if(i==0) a->setChecked(true);
        }
        auto eraser=editingTools->addAction(QIcon(new GpdfToolIcon(7)),gpdfTr("Borrador de resaltados, subrayados y trazos")); eraser->setObjectName("editTool4"); eraser->setShortcut(QKeySequence(Qt::Key_F5)); eraser->setCheckable(true); group->addAction(eraser); addAction(eraser);
        connect(eraser,&QAction::triggered,this,[this]{ if(!view->finishText()) { if(auto previous=findChild<QAction*>(QString("editTool%1").arg(int(view->tool)))) previous->setChecked(true); return; } view->tool=PageView::Eraser; view->resetSelection(); view->updateEraserCursor(view->mapFromGlobal(QCursor::pos())); view->update(); });
        auto highlightAction=editingAction(gpdfTr("Resaltar"),[this]{ std::lock_guard guard(PdfDocument::apiMutex()); if(!pdf.loaded() || view->first<0 || view->last<0) return; if(!pdf.highlight(view->first,view->last,view->highlightColor)) error(pdf.error()); else { view->resetSelection(); refresh(); } });
        highlightAction->setObjectName("highlightAction"); highlightAction->setIcon(QIcon(new GpdfToolIcon(4))); addAction(highlightAction);
        auto underlineAction=editingAction(gpdfTr("Subrayar"),[this]{ std::lock_guard guard(PdfDocument::apiMutex()); if(!pdf.loaded() || view->first<0 || view->last<0) return; if(!pdf.underline(view->first,view->last,view->underlineColor,view->underlineWidth)) error(pdf.error()); else { view->resetSelection(); refresh(); } });
        underlineAction->setObjectName("underlineAction"); underlineAction->setIcon(QIcon(new GpdfToolIcon(5,view->underlineColor))); addAction(underlineAction);
        togglePanel=new QAction(gpdfTr("Anotaciones"),this);
        addAction(togglePanel);
        togglePanel->setIcon(QIcon(new GpdfToolIcon(9)));
        togglePanel->setIconVisibleInMenu(false);
        auto annotationsToggle=new QToolButton; annotationsToggle->setDefaultAction(togglePanel);
        annotationsToggle->setToolButtonStyle(Qt::ToolButtonIconOnly); annotationsToggle->setIconSize(QSize(24,24)); annotationsToggle->setAccessibleName(togglePanel->text());
        rightLayout->addWidget(annotationsToggle,0,Qt::AlignRight);

        togglePanel->setObjectName("toggleAnnotations");
        togglePanel->setCheckable(true); togglePanel->setChecked(false);
        panel->hide();
        togglePanel->setToolTip(gpdfTr("Mostrar u ocultar anotaciones"));
        togglePanel->setShortcut(QKeySequence("Ctrl+N"));
        connect(togglePanel,&QAction::toggled,this,[this,panel](bool visible){ panel->setVisible(visible); if(visible) refreshPanel(view->selectedAnnotation); });
        connect(annotations,&QListWidget::itemActivated,[this](QListWidgetItem*){ editSelected(); });
        connect(annotations,&QListWidget::currentRowChanged,[this](int row){ selectAnnotation(row); });
        annotations->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(annotations,&QListWidget::customContextMenuRequested,this,[this](QPoint position){
            auto item=annotations->itemAt(position);
            if(!item) return;
            const int page=item->data(Qt::UserRole).toInt();
            const int index=item->data(Qt::UserRole+1).toInt();
            annotations->setCurrentItem(item);
            if(page!=pdf.pageIndex() || index!=selectedAnnotationIndex()) return;
            QMenu menu(annotations);
            menu.addAction(gpdfTr("Editar"),this,[this]{ editSelected(); })->setEnabled(hasAnnotationEditor(index));
            menu.addAction(gpdfTr("Color"),this,[this]{ colorSelected(); })->setEnabled(pdf.canColorAnnotation(index));
            menu.addAction(gpdfTr("Borrar"),this,[this]{ deleteSelected(); })->setEnabled(pdf.canEditAnnotation(index));
            menu.exec(annotations->viewport()->mapToGlobal(position));
        });
        auto removeAction=new QAction(annotations);
        removeAction->setShortcut(QKeySequence()); removeAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        annotations->addAction(removeAction);
        connect(removeAction,&QAction::triggered,[this]{ deleteSelected(); });
        editAction=new QAction(annotations);
        editAction->setEnabled(false);
        editAction->setObjectName("editSelectedAnnotationAction");
        editAction->setShortcut(QKeySequence()); editAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        annotations->addAction(editAction);
        connect(editAction,&QAction::triggered,[this]{ editSelected(); });
        view->activated=[this](int){ refreshPanel(); };
        view->annotationSelected=[this](int index){ int row=annotationRow(pdf.pageIndex(),index); annotations->setCurrentRow(row); view->selectedAnnotation=index; view->update(); };
        view->navigate=[this](int direction){ page(direction); };
        view->linkActivated=[this](const PdfDocument::LinkTarget& link){
            if(link.page>=0) {
                if(!view->finishText()) return;
                jumpTo(link.page);
                if(pdf.pageIndex()!=link.page) return;
                if(link.hasX || link.hasY) {
                    auto position=pdf.normalizedToPage(link.page,{0,0});
                    if(link.hasX) position.setX(link.position.x());
                    if(link.hasY) position.setY(link.position.y());
                    auto point=view->devicePoint(position);
                    scroll->horizontalScrollBar()->setValue(int(point.x()));
                    scroll->verticalScrollBar()->setValue(int(point.y()));
                }
            } else if(!link.url.isEmpty()) QDesktopServices::openUrl(link.url);
        };
        view->annotationMoved=[this](int index){ refresh(index); };
        scroll->viewport()->installEventFilter(this);
        connect(scroll->verticalScrollBar(),&QScrollBar::valueChanged,[this](int){ view->hideComment(); if(!updatingView) lastSearchRow=-1; scrolling(); });
        view->changed=[this]{ refresh(view->tool==PageView::Eraser ? -1 : pdf.annotationCount()-1); }; view->report=[this](QString message){ error(message); };
        selectAnnotation(-1);
        createFileActions(); createEditActions(); createViewActions(); createReadingActions(); createGoActions();
        workbenchAction=new QAction(currentUiLanguage()=="es" ? QStringLiteral("&Workbench") : QStringLiteral("Workbench"),this);workbenchAction->setObjectName("workbenchAction");workbenchAction->setShortcut(QKeySequence("Ctrl+Shift+W"));addAction(workbenchAction);
        connect(workbenchAction,&QAction::triggered,this,[this]{ openWorkbench(); });
        createShortcutActions(); createHelpActions();
        professionalPageTimeout.setSingleShot(true);
        professionalPageTimeout.setInterval(750);
        connect(&professionalPageTimeout,&QTimer::timeout,this,[this]{ updateProfessionalPageIndicator(); });
        professionalExitTimeout.setSingleShot(true);
        professionalExitTimeout.setTimerType(Qt::PreciseTimer);
        professionalExitTimeout.setInterval(2000);
        connect(&professionalExitTimeout,&QTimer::timeout,this,[this]{ clearProfessionalExitHint(); });
        updateToolTips(); installFileMenu();
        autoScrollTimer=new QTimer(this); autoScrollTimer->setObjectName("autoScrollTimer"); autoScrollTimer->setInterval(16);
        connect(autoScrollTimer,&QTimer::timeout,this,[this]{
            const QPoint offset=QCursor::pos()-autoScrollOrigin;
            updateAutoScrollCursor(offset);
            int distance=offset.y();
            double beyond=std::max(0,std::abs(distance)-autoScrollDeadZone);
            int speed=int(std::min(1200.0,beyond*beyond/600.0))*(distance<0 ? -1 : 1);
            auto bar=scroll->verticalScrollBar(); bar->setValue(bar->value()+speed);
            int horizontal=offset.x();
            double sideways=std::max(0,std::abs(horizontal)-autoScrollDeadZone);
            int horizontalSpeed=int(std::min(1200.0,sideways*sideways/600.0))*(horizontal<0 ? -1 : 1);
            auto horizontalBar=scroll->horizontalScrollBar(); horizontalBar->setValue(horizontalBar->value()+horizontalSpeed);
        });
        qApp->installEventFilter(this);
        checkpointTimer=new QTimer(this); checkpointTimer->setObjectName("checkpointTimer"); checkpointTimer->setSingleShot(true); checkpointTimer->setInterval(1500); connect(checkpointTimer,&QTimer::timeout,this,[this]{ saveSession(); });
        auto periodic=new QTimer(this); periodic->setInterval(15000); connect(periodic,&QTimer::timeout,this,[this]{ if(!documents.empty()) saveSession(); }); periodic->start();
        auto ocrTimer=new QTimer(this); ocrTimer->setObjectName("ocrTimer"); ocrTimer->setInterval(25);
        connect(ocrTimer,&QTimer::timeout,this,[this]{ processDocumentOcr(); }); ocrTimer->start();
        view->refresh();
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        setProfessionalMode(settings.value("reading/professionalMode",false).toBool());
        updateToolbarVisibility();
        advertiseDocumentTransfer();
    }
    ~Window() override {
        QObject::disconnect(qApp,nullptr,this,nullptr);
        QObject::disconnect(QApplication::clipboard(),nullptr,this,nullptr);
        clearDocumentDragFeedback();
        delete ocrService; ocrService=nullptr;
        stopAutoScroll();
        view->shutdownWorkers();
        qApp->removeEventFilter(this);
#ifdef Q_OS_WIN
        if(internalWinId()) RemovePropW(reinterpret_cast<HWND>(internalWinId()),DocumentTransfer::windowProperty());
        if(nativeMenu) {
            SetMenu(reinterpret_cast<HWND>(winId()),nullptr);
            DestroyMenu(nativeMenu);
        }

#endif
    }
    void openDocument(const QString& path) { openPath(path); }
    void openWorkbench(const QStringList& paths={}) {
        if(auto existing=dynamic_cast<Workbench*>(findChild<QDialog*>("workbenchDialog"))) {
            existing->importFiles(paths);existing->raise();existing->activateWindow();return;
        }
        Workbench dialog(this);
        if(pdf.loaded())dialog.setCurrentDocument([this](Workbench& workbench){if(view->finishText())workbench.useSnapshot(pdf,source.isEmpty() ? workbenchTr("PDF actual","Current PDF") : QFileInfo(source).fileName(),source);});
        QTimer::singleShot(0,&dialog,[&dialog,paths]{dialog.importFiles(paths);});
        dialog.exec();
    }
    void presentForExternalOpen() {
        bool minimized=isMinimized();
        auto restore=windowState() & ~Qt::WindowMinimized;
#ifdef Q_OS_WIN
        auto hwnd=reinterpret_cast<HWND>(winId());
        WINDOWPLACEMENT placement{}; placement.length=sizeof(placement);
        if(IsIconic(hwnd)) {
            minimized=true;
            if(GetWindowPlacement(hwnd,&placement) && (placement.flags & WPF_RESTORETOMAXIMIZED)) restore|=Qt::WindowMaximized;
        }
#endif
        if(minimized && !(restore & (Qt::WindowMaximized|Qt::WindowFullScreen))) restore=lastVisibleState;
        if(restore.testFlag(Qt::WindowFullScreen)) showFullScreen();
        else if(restore.testFlag(Qt::WindowMaximized)) showMaximized();
        else if(minimized) showNormal();
        else show();
        raise(); activateWindow();
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") SetForegroundWindow(hwnd);
#endif
    }
    void openExternalDocuments(const QStringList& paths) {
        if(transferBusy || receivingTransfer) { deferredExternalOpens+=paths; return; }
        presentForExternalOpen();
        for(const auto& path:paths) openDocument(path);
        presentForExternalOpen();
    }
    void loadPath(const QString& path) {
        if(!view->finishText()) return;
        if(pdf.open(path)) { documents.clear(); documents.push_back(std::make_unique<DocumentState>()); activeDocument=0; documentOpened(path); }
        else error(pdf.error());
    }
    QString addPersonalBookmark(QString title,int page=-1) {
        if(activeDocument<0 || !pdf.loaded() || title.trimmed().isEmpty()) return {};
        if(page<0) page=pdf.pageIndex();
        if(page>=pdf.pageCount()) return {};
        QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        documents[activeDocument]->personalMarks.append(QJsonObject{{"id",id},{"title",title.trimmed().left(200)},{"page",page}}); persistReading(); refreshPersonalBookmarks(); return id;
    }
    bool renamePersonalBookmark(const QString& id,QString title) {
        if(activeDocument<0 || title.trimmed().isEmpty()) return false;
        auto& marks=documents[activeDocument]->personalMarks; for(int i=0;i<marks.size();++i) { auto mark=marks[i].toObject(); if(mark["id"].toString()==id) { mark["title"]=title.trimmed().left(200); marks[i]=mark; persistReading(); refreshPersonalBookmarks(); return true; } } return false;
    }
    bool removePersonalBookmark(const QString& id) {
        if(activeDocument<0) return false;
        auto& marks=documents[activeDocument]->personalMarks;
        for(int i=0;i<marks.size();++i) if(marks[i].toObject()["id"].toString()==id) { marks.removeAt(i); persistReading(); refreshPersonalBookmarks(); return true; }
        return false;
    }
    bool exportAnnotationsTo(const QString& path) {
        if(!pdf.loaded() || !view->finishText()) return false;
        QFileInfo destination(path); QString suffix=destination.suffix().toLower();
        auto normalized=[](const QString& file) { QFileInfo info(file); QString canonical=info.canonicalFilePath(); return canonical.isEmpty() ? info.absoluteFilePath() : canonical; };
        for(int i=0;i<int(documents.size());++i) if(normalized(path).compare(normalized(i==activeDocument ? source : documents[i]->path),Qt::CaseInsensitive)==0) {
            importantWarning(gpdfTr("La exportación no puede reemplazar un documento abierto.")); return false;
        }
        if(suffix!="md" && suffix!="txt" && suffix!="html") { importantWarning(gpdfTr("Elegir una extensión .md, .txt o .html para exportar.")); return false; }
        bool ok=AnnotationExport::write(path,QFileInfo(source).fileName(),pdf.documentAnnotations());
        if(!ok) importantWarning(gpdfTr("No se pudieron exportar las anotaciones."));
        return ok;
    }

    bool saveSession(bool clean=false) {
        if(restoringSession || sessionClosed) return true;
        if(activeDocument>=0) captureDocument();
        QDir root(sessionDirectory()); if(!root.exists() && !QDir().mkpath(root.absolutePath())) return sessionSaveFailure(gpdfTr("No se pudo crear la copia de recuperación."));
        QJsonArray list;
        for(int i=0;!clean && i<int(documents.size());++i) {
            auto& doc=*documents[i]; auto& engine=i==activeDocument ? pdf : doc.stored;
            QString backup=doc.id+".pdf"; bool dirty=engine.dirty() && !doc.discardOnExit;
            if(dirty && (doc.backupRevision!=engine.revision() || !root.exists(backup))) {
                if(!engine.saveRecovery(root.filePath(backup))) return sessionSaveFailure(gpdfTr("No se pudo crear la copia de recuperación."));
                doc.backupRevision=engine.revision();
            }
            QJsonObject item={{"path",doc.path},{"id",doc.id},{"backup",dirty ? backup : QString()},{"page",engine.pageIndex()},{"mode",int(doc.mode)},{"fit",int(doc.fit)},{"scale",doc.scale},{"rotation",doc.rotation},{"vertical",doc.vertical},{"horizontal",doc.horizontal},{"scope",doc.scope},{"type",doc.type},{"query",doc.query},{"searchVisible",doc.searchVisible},{"annotationsVisible",doc.annotationsVisible}};
            item["marks"]=doc.personalMarks;
            if(i==activeDocument && !clean) item["draft"]=view->editorDraft();
            list.append(item);
        }
        for(const auto& pending:pendingRecoveryItems) list.append(pending);
        QString activeId=!clean && activeDocument>=0 ? documents[activeDocument]->id : QString();
        if(!SessionStore::write(root,QJsonObject{{"version",1},{"clean",clean},{"active",clean ? -1 : activeDocument},{"activeId",activeId},{"documents",list}}))
            return sessionSaveFailure(ocrLabel("No se pudo guardar la sesión de recuperación.","The recovery session could not be saved."));
        sessionSaveWarningShown=false;
        return true;
    }

    void restoreWindow() {
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        auto geometry=settings.value("window/geometry").toByteArray();
        if(!geometry.isEmpty()) restoreGeometry(geometry);
        QSize savedSize=settings.value("window/size").toSize(); if(savedSize.isValid()) resize(savedSize);
        auto state=Qt::WindowStates(settings.value("window/state",0).toInt()) & Qt::WindowMaximized;
        setWindowState(state);
        show();
    }
    void restoreSession() {
        QDir root(sessionDirectory()); auto manifest=SessionStore::read(root); if(manifest.isEmpty()) return;
        auto list=manifest["documents"].toArray(); if(list.isEmpty()) return;
        if(manifest["clean"].toBool()) {
            QJsonArray pending;
            for(auto value:list) {
                auto item=value.toObject();
                if(!item["backup"].toString().isEmpty() || !item["draft"].toObject().isEmpty()) pending.append(item);
            }
            list=pending; if(list.isEmpty()) return;
        }
        bool recovery=false; for(auto value:list) { auto item=value.toObject(); if(!item["backup"].toString().isEmpty() || !item["draft"].toObject().isEmpty()) recovery=true; }
        bool recover=!recovery || !recoveryDirectoryOverride.isEmpty() || QMessageBox::question(this,gpdfTr("Recuperar cambios"),gpdfTr("Hay cambios de la sesión anterior que no se guardaron. ¿Desea recuperarlos?"),QMessageBox::Yes|QMessageBox::No,QMessageBox::Yes)==QMessageBox::Yes;
        restoringSession=true; pendingRecoveryItems=QJsonArray(); QVector<QJsonObject> restored;
        QVector<int> originalIndexes; int manifestIndex=-1;
        for(auto value:list) {
            ++manifestIndex;
            auto item=value.toObject(); QString path=item["path"].toString(),backup=item["backup"].toString();
            auto preservePending=[&]{ if(recover && (!backup.isEmpty() || !item["draft"].toObject().isEmpty())) pendingRecoveryItems.append(item); };
            bool useBackup=recover && !backup.isEmpty() && QFileInfo(backup).fileName()==backup && root.exists(backup);
            QString readPath=useBackup ? root.filePath(backup) : path;
            if(!QFileInfo::exists(readPath)) { preservePending(); continue; }
            int oldSize=int(documents.size()); openPath(readPath);
            if(int(documents.size())==oldSize) { preservePending(); continue; }
            auto& doc=*documents.back(); doc.id=item["id"].toString(doc.id); if(QUuid(doc.id).isNull()) doc.id=QUuid::createUuid().toString(QUuid::WithoutBraces);
            source=path; doc.path=path; doc.personalMarks=item["marks"].toArray(); if(doc.personalMarks.isEmpty()) { QSettings reading(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); doc.personalMarks=QJsonDocument::fromJson(reading.value(readingKey(path)).toByteArray()).object()["marks"].toArray(); } if(useBackup) pdf.markRecovered();
            doc.mode=PageView::Mode(std::clamp(item["mode"].toInt(),0,2)); doc.fit=PageView::Fit(std::clamp(item["fit"].toInt(),0,3)); doc.scale=std::clamp(item["scale"].toDouble(1.25),minZoom,maxZoom); doc.rotation=std::clamp(item["rotation"].toInt(),0,3); doc.vertical=std::max(0,item["vertical"].toInt()); doc.horizontal=std::max(0,item["horizontal"].toInt()); doc.scope=std::clamp(item["scope"].toInt(),0,1); doc.type=std::clamp(item["type"].toInt(),0,annotationTypeFilter->count()-1); doc.query=item["query"].toString(); doc.searchVisible=item["searchVisible"].toBool(); doc.annotationsVisible=item["annotationsVisible"].toBool();
            pdf.setPage(std::clamp(item["page"].toInt(),0,std::max(0,pdf.pageCount()-1)));
            view->mode=doc.mode; view->fit=doc.fit; view->scale=doc.scale; view->rotation=doc.rotation;
            { QSignalBlocker a(viewMode),b(annotationScope),c(annotationTypeFilter); viewMode->setCurrentIndex(int(doc.mode)); annotationScope->setCurrentIndex(doc.scope); annotationTypeFilter->setCurrentIndex(doc.type); } refresh();
            // Store this restored state before opening the next file.
            searchInput->setText(doc.query); searchAction->setChecked(doc.searchVisible); togglePanel->setChecked(doc.annotationsVisible); scroll->verticalScrollBar()->setValue(doc.vertical); scroll->horizontalScrollBar()->setValue(doc.horizontal);
            restored.append(item); originalIndexes.append(manifestIndex);
        }
        if(!documents.empty()) {
            int active=-1; QString activeId=manifest["activeId"].toString();
            if(!activeId.isEmpty()) for(int i=0;i<int(documents.size());++i) if(documents[i]->id==activeId) { active=i; break; }
            if(active<0) active=originalIndexes.indexOf(manifest["active"].toInt());
            if(active<0) active=0;
            switchDocument(active);
            auto& doc=*documents[active]; viewMode->setCurrentIndex(int(doc.mode)); annotationScope->setCurrentIndex(doc.scope); annotationTypeFilter->setCurrentIndex(doc.type); refresh();
            updatingView=true; scroll->verticalScrollBar()->setValue(doc.vertical); scroll->horizontalScrollBar()->setValue(doc.horizontal); updatingView=false;
            if(recover && active<restored.size()) view->restoreDraft(restored[active]["draft"].toObject());
        }
        restoringSession=false; saveSession();
    }
protected:
    static QStringList droppedPdfPaths(const QMimeData* data) {
        QStringList paths;
        for(const auto& url:data->urls()) {
            if(!url.isLocalFile()) continue;
            const QFileInfo file(url.toLocalFile());
            if(file.isFile() && file.suffix().compare("pdf",Qt::CaseInsensitive)==0)
                paths.append(file.absoluteFilePath());
        }
        paths.removeDuplicates();
        return paths;
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        updateFileDropHint(event);
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        updateFileDropHint(event);
    }
    void updateFileDropHint(QDropEvent* event) {
        const auto action=fileDropAction(event);
        if(action!=Qt::IgnoreAction && !droppedPdfPaths(event->mimeData()).isEmpty()) {
            event->setDropAction(action); event->accept();
            fileDropHint->setText(event->modifiers().testFlag(Qt::ControlModifier)
                ? workbenchTr("Soltar para añadir PDFs al Workbench","Drop to add PDFs to Workbench")
                : workbenchTr("Soltar para abrir PDFs · Ctrl: abrir en Workbench","Drop to open PDFs · Ctrl: open in Workbench"));
            fileDropHint->adjustSize();
            positionFileDropHint();
            fileDropOutline->raise();
            fileDropOutline->show();
            fileDropHint->raise();
            fileDropHint->show();
        } else { clearFileDropHint(); event->ignore(); }
    }
    void dragLeaveEvent(QDragLeaveEvent* event) override {
        clearFileDropHint();
        event->accept();
    }
    void dropEvent(QDropEvent* event) override {
        clearFileDropHint();
        const auto paths=droppedPdfPaths(event->mimeData());
        const auto action=fileDropAction(event);
        if(paths.isEmpty() || action==Qt::IgnoreAction) { event->ignore(); return; }
        event->setDropAction(action); event->accept();
        const bool workbench=event->modifiers().testFlag(Qt::ControlModifier);
        QTimer::singleShot(0,this,[this,paths,workbench]{ if(workbench)openWorkbench(paths);else openExternalDocuments(paths); });
    }
    void resizeEvent(QResizeEvent* event) override {
        QMainWindow::resizeEvent(event);
        updateToolbarLayout();
        if(fileDropHint && fileDropHint->isVisible()) positionFileDropHint();
    }
    void changeEvent(QEvent* event) override {
        QMainWindow::changeEvent(event);
        if(event->type()==QEvent::WindowStateChange) {
            if(!isMinimized()) {
                lastVisibleState=windowState() & (Qt::WindowMaximized|Qt::WindowFullScreen);
                updateToolbarLayout();
            }
            else {
                auto old=static_cast<QWindowStateChangeEvent*>(event)->oldState();
                if(!old.testFlag(Qt::WindowMinimized)) lastVisibleState=old & (Qt::WindowMaximized|Qt::WindowFullScreen);
            }
        }
#ifdef Q_OS_WIN
        if((event->type()==QEvent::WindowStateChange || event->type()==QEvent::ActivationChange)
           && !isMinimized() && !isFullScreen() && QApplication::platformName()=="windows") {
            QTimer::singleShot(0,this,[this]{
                if(!isMinimized() && !isFullScreen()) {
                    applyNativeWindowTheme(reinterpret_cast<HWND>(winId()),view->darkMode);
                    menuBar()->update();
                }
            });
        }
#endif
        if(event->type()==QEvent::WindowStateChange && isFullScreen()) {
            installFileMenu();
            QTimer::singleShot(0,this,[this]{ if(isFullScreen()) installFileMenu(); });
        }
    }
    QMenu* createPopupMenu() override { return nullptr; }
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray& type,void* message,qintptr* result) override {
        if(handleDocumentTransferEvent(message,result)) return true;
        auto msg=static_cast<MSG*>(message);
        if(msg->message==WM_SETCURSOR && LOWORD(msg->lParam)==HTCLIENT && autoScrollTimer && autoScrollTimer->isActive()) {
            if(auto cursor=NativeScrollCursor::handle(autoScrollDirection)) { SetCursor(cursor); *result=TRUE; return true; }
        }
        if(restoringMaximizedFrame && msg->message==WM_WINDOWPOSCHANGING) {
            auto position=reinterpret_cast<WINDOWPOS*>(msg->lParam);
            // Qt first applies the old normal rectangle. Keep the frame at its final
            // maximized bounds throughout that intermediate native operation.
            if(!(position->flags & SWP_NOMOVE)) { position->x=fullscreenMaximizedFrame.left; position->y=fullscreenMaximizedFrame.top; }
            if(!(position->flags & SWP_NOSIZE)) { position->cx=fullscreenMaximizedFrame.right-fullscreenMaximizedFrame.left; position->cy=fullscreenMaximizedFrame.bottom-fullscreenMaximizedFrame.top; }
        }
        // Qt can reattach its cached native menu during the first fullscreen transition.
        if(isFullScreen() && (msg->message==WM_WINDOWPOSCHANGED || msg->message==WM_SHOWWINDOW)) {
            auto hwnd=reinterpret_cast<HWND>(winId());
            if(GetMenu(hwnd)) { SetMenu(hwnd,nullptr); DrawMenuBar(hwnd); }
        }
        if(nativeMenu && msg->message==WM_COMMAND && HIWORD(msg->wParam)==0 && msg->lParam==0) {
            const UINT id=LOWORD(msg->wParam);
            if(id==workbenchCommand) {*result=0;workbenchAction->trigger();return true;}
            if(id>=fileCommandBase && id<fileCommandBase+UINT(fileActions.size())) {
                *result=0;
                fileActions[int(id-fileCommandBase)]->trigger();
                return true;
            }
            if(id>=editCommandBase && id<editCommandBase+UINT(editActions.size())) {
                *result=0; auto action=editActions[int(id-editCommandBase)]; if(action->isEnabled()) action->trigger(); return true;
            }
            if(id>=viewCommandBase && id<viewCommandBase+UINT(viewActions.size())) {
                *result=0; auto action=viewActions[int(id-viewCommandBase)]; if(action->isEnabled()) action->trigger(); return true;
            }
        }
        if(nativeMenu && msg->message==WM_COMMAND && HIWORD(msg->wParam)==0 && msg->lParam==0) {
            UINT id=LOWORD(msg->wParam);
            for(auto list:{goActions,shortcutMenuActions,helpActions}) for(auto action:list) if(action->property("nativeCommand").toUInt()==id && action->isEnabled()) { action->trigger(); *result=0; return true; }
        }
        if(nativeMenu && msg->message==WM_INITMENUPOPUP) {
            auto popup=reinterpret_cast<HMENU>(msg->wParam);
            if(!recentFiles.isEmpty() && GetMenuItemID(popup,0)==recentActions.first()->property("nativeCommand").toUInt()) {
                refreshRecentAvailability();
                updateFileActions();
            }
            updateEditActions(); updateGoActions(); syncViewActions(); }
        return QMainWindow::nativeEvent(type,message,result);
    }
#endif
    bool eventFilter(QObject* object,QEvent* event) override {
        if(object==this && (event->type()==QEvent::WindowDeactivate || event->type()==QEvent::Hide)) {
            professionalPageTimeout.stop();
            clearProfessionalExitHint();
            professionalControlHeld=professionalSpaceHeld=false; updateProfessionalPageIndicator();
        }
        if(auto widget=qobject_cast<QWidget*>(object); widget && widget!=this && widget->window()==this) {
            const auto type=event->type();
            if(type==QEvent::DragEnter || type==QEvent::DragMove || type==QEvent::Drop) {
                auto drop=static_cast<QDropEvent*>(event);
                if(!droppedPdfPaths(drop->mimeData()).isEmpty()) {
                    if(type==QEvent::Drop) dropEvent(drop);
                    else updateFileDropHint(drop);
                    return true;
                }
            } else if(type==QEvent::DragLeave && fileDropHint->isVisible()) {
                dragLeaveEvent(static_cast<QDragLeaveEvent*>(event));
            }
        }
        if(professionalExitTimeout.isActive() &&
           (event->type()==QEvent::MouseButtonPress || event->type()==QEvent::Wheel ||
            (event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key()!=Qt::Key_Escape))) clearProfessionalExitHint();
        if(professionalMode && (event->type()==QEvent::KeyPress || event->type()==QEvent::KeyRelease || event->type()==QEvent::ShortcutOverride)) {
            auto widget=qobject_cast<QWidget*>(object); auto key=static_cast<QKeyEvent*>(event);
            if(widget && widget->window()==this && (key->key()==Qt::Key_Control || key->key()==Qt::Key_Space)) {
                bool editing=false;
                for(auto parent=widget;parent && parent!=this;parent=parent->parentWidget())
                    if(qobject_cast<QLineEdit*>(parent) || qobject_cast<QTextEdit*>(parent) || qobject_cast<QPlainTextEdit*>(parent) || qobject_cast<QComboBox*>(parent) || qobject_cast<QAbstractSpinBox*>(parent)) editing=true;
                const bool space=key->key()==Qt::Key_Space;
                const bool reserveSpace=space && !editing && pdf.loaded();
                if(event->type()!=QEvent::ShortcutOverride && !key->isAutoRepeat()) {
                    if(event->type()==QEvent::KeyRelease || !editing) {
                        (space ? professionalSpaceHeld : professionalControlHeld)=event->type()==QEvent::KeyPress;
                        if(event->type()==QEvent::KeyPress) professionalPageTimeout.stop();
                        updateProfessionalPageIndicator();
                    }
                }
                // Space is a temporary page hint in reading mode, never while typing.
                if(reserveSpace) { key->accept(); return true; }
            }
        }
        if(dragFeedbackTimer && dragFeedbackTimer->isActive()) {
            if(event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape) {
                nativeDocumentMove=false; static_cast<DocumentTabBar*>(documentTabs)->cancelDocumentDrag(); clearDocumentDragFeedback(); return true;
            }
            if(object==this && (event->type()==QEvent::Hide || event->type()==QEvent::WindowDeactivate)) {
                static_cast<DocumentTabBar*>(documentTabs)->cancelDocumentDrag(); clearDocumentDragFeedback();
            }
        }
        if(object==this && (event->type()==QEvent::Show || event->type()==QEvent::WinIdChange)) advertiseDocumentTransfer();
        if(event->type()==QEvent::ToolTip) {
            for(auto widget=qobject_cast<QWidget*>(object);widget;widget=widget->parentWidget()) {
                if(widget->property("suppressHoverHelp").toBool()) return true;
                if(widget==this) break;
            }
        }
#ifdef Q_OS_WIN
        if(event->type()==QEvent::Show && QApplication::platformName()=="windows") {
            auto widget=qobject_cast<QWidget*>(object);
            // Native dialogs own their chrome; do not materialize Qt's hidden print container.
            if(widget && widget->isWindow() && !widget->testAttribute(Qt::WA_DontShowOnScreen) && !qobject_cast<QPrintDialog*>(widget)) {
                QPointer<QWidget> target=widget;
                QTimer::singleShot(0,widget,[target]{
                    if(target && target->isVisible() && !target->isMinimized() && !target->isFullScreen())
                        applyNativeWindowTheme(reinterpret_cast<HWND>(target->winId()),QApplication::palette().color(QPalette::Window).lightness()<100);
                });
            }
        }
#endif
        if(view && object==this && (event->type()==QEvent::WindowDeactivate || event->type()==QEvent::Hide)) view->cancelAnnotationDrag();
        if(view && view->commentVisible() && (event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick)) {
            auto widget=qobject_cast<QWidget*>(object);
            if(widget && widget->window()==this && !view->commentContains(widget)) view->hideComment();
        }
        if(event->type()==QEvent::Wheel && static_cast<QWheelEvent*>(event)->modifiers().testFlag(Qt::ControlModifier)) {
            auto widget=qobject_cast<QWidget*>(object);
            if(widget && (widget==view || widget==scroll->viewport())) {
                auto wheel=static_cast<QWheelEvent*>(event);
                if(pdf.loaded() && wheel->angleDelta().y()) {
                    int delta=wheel->angleDelta().y();
                    if((delta>0 && zoomWheelRemainder<0) || (delta<0 && zoomWheelRemainder>0)) zoomWheelRemainder=0;
                    zoomWheelRemainder+=delta; int steps=zoomWheelRemainder/120; zoomWheelRemainder%=120;
                    if(steps) { int percent=int(std::lround((view->fit==PageView::Manual ? view->scale : view->effectiveScale)*100)); setZoom((percent+steps*25)/100.0,scroll->viewport()->mapFromGlobal(wheel->globalPosition().toPoint())); }
                }
                wheel->accept(); return true;
            }
        }
        if(autoScrollTimer && autoScrollTimer->isActive()) {
            if((event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick)) { stopAutoScroll(); return true; }
            if(object==this && (event->type()==QEvent::WindowDeactivate || event->type()==QEvent::Hide)) stopAutoScroll();
        }
        if(pdf.loaded() && (object==view || object==scroll->viewport()) && (event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick) && static_cast<QMouseEvent*>(event)->button()==Qt::MiddleButton) {
            if(!view->finishText()) return true;
            autoScrollOrigin=static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
            autoScrollDirection=NativeScrollCursor::Neutral;
            QApplication::setOverrideCursor(NativeScrollCursor::cursor(autoScrollDirection));
            autoScrollTimer->start(); updateAutoScrollCursor({}); return true;
        }
        if(!pdf.loaded() && (object==view || object==scroll->viewport()) && event->type()==QEvent::MouseButtonPress) {
            auto mouse=static_cast<QMouseEvent*>(event);
            if(mouse->button()==Qt::LeftButton) { open(); return true; }
        }
        if(event->type()==QEvent::KeyPress || event->type()==QEvent::ShortcutOverride) {
            auto key=static_cast<QKeyEvent*>(event);
            auto widget=qobject_cast<QWidget*>(object);
            if(widget && widget->window()==this) {
                if(view->commentContains(widget) && (key->matches(QKeySequence::Copy) || key->matches(QKeySequence::SelectAll))) {
                    if(event->type()==QEvent::ShortcutOverride) { key->accept(); return true; }
                    return false;
                }
                auto isTextControl=[this](QWidget* target) {
                    for(auto parent=target;parent && parent!=this;parent=parent->parentWidget())
                        if(qobject_cast<QLineEdit*>(parent) || qobject_cast<QTextEdit*>(parent) || qobject_cast<QPlainTextEdit*>(parent) || qobject_cast<QComboBox*>(parent) || qobject_cast<QAbstractSpinBox*>(parent)) return true;
                    return false;
                };
                // Ignored keys can bubble from an editor to its parent widget.
                auto focused=QApplication::focusWidget();
                const bool editing=isTextControl(widget) || (focused && focused->window()==this && isTextControl(focused));
                auto textEditor=[](QWidget* target) {
                    return qobject_cast<QLineEdit*>(target) || qobject_cast<QTextEdit*>(target) || qobject_cast<QPlainTextEdit*>(target);
                };
                if(key->matches(QKeySequence::Paste) && (textEditor(widget) || (focused && focused->window()==this && textEditor(focused)))) {
                    if(event->type()==QEvent::ShortcutOverride) { key->accept(); return true; }
                    return false;
                }
                QKeySequence pressed=key->key()==Qt::Key_Backtab
                    ? QKeySequence(QKeyCombination(key->modifiers()|Qt::ShiftModifier,Qt::Key_Tab))
                    : QKeySequence(key->keyCombination());
                const bool searchFocused=focused==searchInput || focused==searchResults || (focused && searchResults->isAncestorOf(focused));
                // Contextual search keys must win before editor handling and user shortcuts.
                const bool searchNavigation=searchFocused && !searchPanel->isHidden() &&
                    ((key->modifiers()==Qt::NoModifier && (key->key()==Qt::Key_Up || key->key()==Qt::Key_Down)) ||
                     ((key->modifiers()==Qt::NoModifier || key->modifiers()==Qt::ShiftModifier) &&
                      (key->key()==Qt::Key_Return || key->key()==Qt::Key_Enter)));
                if(searchNavigation) {
                    key->accept();
                    if(event->type()==QEvent::KeyPress)
                        searchEnter(key->key()==Qt::Key_Up || key->modifiers()==Qt::ShiftModifier ? -1 : 1);
                    return true;
                }
                const bool inlineActive=view->textEditing();
                const bool canCancel=inlineActive || autoScrollTimer->isActive() || view->annotationDragging() || view->commentVisible();
                if(professionalMode && pdf.loaded() && !editing && !canCancel
                   && key->key()==Qt::Key_Escape && key->modifiers()==Qt::NoModifier) {
                    key->accept();
                    if(event->type()==QEvent::KeyPress && !key->isAutoRepeat()) requestProfessionalExit();
                    return true;
                }
                // Reserve typing and editor navigation before Qt's QAction shortcut dispatch.
                // Enter/Escape retain their contextual search and annotation behavior.
                if(editing && !(key->modifiers() & (Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))
                   && key->key()!=Qt::Key_Return && key->key()!=Qt::Key_Enter && key->key()!=Qt::Key_Escape) {
                    if(event->type()==QEvent::ShortcutOverride) { key->accept(); return true; }
                    if(focused && focused->window()==this && isTextControl(focused)
                       && widget!=focused && !focused->isAncestorOf(widget) && !key->text().isEmpty()) return true;
                    return false;
                }
                for(auto action:shortcutActions) {
                    if(editing && (action->objectName()=="deleteSelectionAction" || ((action->objectName()=="goPrevious" || action->objectName()=="goNext") && key->modifiers()==Qt::NoModifier))) continue;
                    if(!action->isEnabled()) continue;
                    QString name=action->objectName();
                    if(name=="confirmTextAction" && (!inlineActive || searchFocused)) continue;
                    if(name=="cancelContextAction" && !canCancel && !isFullScreen()) continue;
                    if(name=="searchEnterAction" && !searchFocused) continue;
                    for(const auto& shortcut:action->shortcuts()) if(!shortcut.isEmpty() && shortcut==pressed) {
                        if(event->type()==QEvent::ShortcutOverride) key->accept(); else action->trigger();
                        return true;
                    }
                }
                if(!editing && pdf.loaded() && key->modifiers()==Qt::ControlModifier
                   && (widget==view || widget==scroll || widget==scroll->viewport())
                   && (key->key()==Qt::Key_Left || key->key()==Qt::Key_Right || key->key()==Qt::Key_Up || key->key()==Qt::Key_Down)) {
                    key->accept();
                    if(event->type()==QEvent::KeyPress) {
                        const bool horizontal=key->key()==Qt::Key_Left || key->key()==Qt::Key_Right;
                        auto bar=horizontal ? scroll->horizontalScrollBar() : scroll->verticalScrollBar();
                        const int direction=key->key()==Qt::Key_Left || key->key()==Qt::Key_Up ? -1 : 1;
                        bar->setValue(bar->value()+direction*qMax(bar->singleStep()*5,bar->pageStep()/3));
                    }
                    return true;
                }
            }
        }
        if(object==scroll->viewport() && event->type()==QEvent::Resize) {
            bool previous=updatingView; updatingView=true;
            view->setViewportSize(scroll->viewport()->size());
            updatingView=previous; syncViewActions();
            updateProfessionalPageIndicator();
            if(professionalExitHint && !professionalExitHint->isHidden()) positionProfessionalExitHint();
            if(fileDropHint->isVisible()) positionFileDropHint();
        }
        return QMainWindow::eventFilter(object,event);
    }
    void closeEvent(QCloseEvent* event) override {
        if(transferBusy || receivingTransfer) { event->ignore(); return; }
        clearDocumentDragFeedback();
        int original=activeDocument;
        for(int i=0;i<int(documents.size());++i) { if(!switchDocument(i) || !confirmDiscard()) { for(auto& doc:documents) doc->discardOnExit=false; switchDocument(original); event->ignore(); return; } }
        switchDocument(original); saveSession(true); sessionClosed=true; checkpointTimer->stop();
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        settings.setValue("window/geometry",isFullScreen() ? fullscreenRestoreSavedGeometry : saveGeometry());
        settings.setValue("window/size",isFullScreen() ? fullscreenRestoreGeometry.size() : (isMaximized() || isMinimized() ? normalGeometry().size() : size()));
        settings.setValue("window/state",int((isFullScreen() ? fullscreenRestoreState : isMinimized() ? lastVisibleState : windowState()) & Qt::WindowMaximized));
        event->accept();
    }
private:
    bool transferBusy=false,receivingTransfer=false,nativeDocumentMove=false;
    QStringList deferredExternalOpens;
    QSet<QString> receivedTransferTokens;
    QPointer<QWidget> dragPreview,dropIndicator;
    QTimer* dragFeedbackTimer=nullptr;
    QTimer* dropIndicatorTimer=nullptr;
    QString dragDocumentId;
    bool dragWholeWindow=false;
    quintptr dragPreviewTarget=0;
    void updateDocumentDragFeedback(int index,bool wholeWindow);
    void refreshDocumentDragFeedback();
    void clearDocumentDragFeedback();
    void showDocumentTransferProgress(const QString& message);
    void showDocumentTransferResult(int insertion,int count);
    void advertiseDocumentTransfer();
    void dropDocumentTab(int index,QPoint globalPosition);
    QJsonObject prepareDocumentTransfer(const QVector<int>& indexes);
    bool receiveDocumentTransfer(const QJsonObject& request,int insertionIndex);
    void completeDocumentTransfer(const QJsonObject& request,bool accepted);
    void resumeAfterDocumentTransfer();
#ifdef Q_OS_WIN
    bool acceptsDocumentTransferAt(QPoint nativePosition) const;
    void showDocumentDropIndicator(QPoint nativePosition);
    void clearDocumentDropIndicator();
    int documentTransferInsertionIndex(QPoint nativePosition) const;
    bool handleDocumentTransferEvent(void* message,qintptr* result);
    void sendDocumentTransfer(HWND destination,const QVector<int>& indexes,QPoint nativePosition);
#endif
    bool sessionClosed=false;
    Qt::WindowStates lastVisibleState=Qt::WindowNoState;
    bool printDialogActive=false;
    bool professionalMode=false;
    bool toolbarRequestedVisible=true;
    void updateToolbarVisibility() {
        mainToolbar->setVisible(pdf.loaded() && !professionalMode && toolbarRequestedVisible);
        if(auto action=findChild<QAction*>("toggleToolbarAction"))action->setEnabled(pdf.loaded() && !professionalMode);
    }
    bool professionalControlHeld=false,professionalSpaceHeld=false;
    QLabel* professionalPageIndicator=nullptr;
    QGraphicsOpacityEffect* professionalPageOpacity=nullptr;
    QPropertyAnimation* professionalPageFade=nullptr;
    QTimer professionalPageTimeout;
    QTimer professionalExitTimeout;
    QLabel* professionalExitHint=nullptr;
    QGraphicsOpacityEffect* professionalExitOpacity=nullptr;
    QPropertyAnimation* professionalExitFade=nullptr;
    static constexpr auto professionalHintStyle="QLabel { color: white; background: rgba(28, 34, 44, 210); border-radius: 6px; padding: 6px 10px; font-size: 12px; }";
    void clearProfessionalExitHint() {
        professionalExitTimeout.stop();
        if(professionalExitHint && !professionalExitHint->isHidden()) fadeProfessionalExitHint(0.0);
    }
    void fadeProfessionalExitHint(qreal opacity) {
        if(professionalExitFade->state()==QAbstractAnimation::Running && professionalExitFade->endValue().toReal()==opacity) return;
        professionalExitFade->stop();
        professionalExitFade->setStartValue(professionalExitOpacity->opacity());
        professionalExitFade->setEndValue(opacity);
        professionalExitFade->start();
    }
    void positionProfessionalExitHint() {
        constexpr int margin=14;
        const int width=std::max(1,scroll->viewport()->width()-2*margin);
        const int hintWidth=std::min(width,professionalExitHint->sizeHint().width());
        const int hintHeight=std::max(professionalExitHint->minimumSizeHint().height(),professionalExitHint->heightForWidth(hintWidth));
        professionalExitHint->setGeometry(margin,std::max(0,scroll->viewport()->height()-hintHeight-margin),hintWidth,hintHeight);
    }
    void requestProfessionalExit() {
        if(professionalExitTimeout.isActive()) { setProfessionalMode(false); return; }
        if(!professionalExitHint) {
            professionalExitHint=new QLabel(ocrLabel("Presionar Escape nuevamente para salir del modo profesional","Press Escape again to exit professional mode"),scroll->viewport());
            professionalExitHint->setObjectName("professionalExitHint");
            professionalExitHint->setAttribute(Qt::WA_TransparentForMouseEvents);
            professionalExitHint->setWordWrap(true);
            professionalExitHint->setStyleSheet(professionalHintStyle);
            professionalExitOpacity=new QGraphicsOpacityEffect(professionalExitHint);
            professionalExitOpacity->setOpacity(0);
            professionalExitHint->setGraphicsEffect(professionalExitOpacity);
            professionalExitFade=new QPropertyAnimation(professionalExitOpacity,"opacity",professionalExitHint);
            professionalExitFade->setDuration(200);
            connect(professionalExitFade,&QPropertyAnimation::finished,this,[this]{
                if(professionalExitOpacity->opacity()==0) professionalExitHint->hide();
            });
        }
        positionProfessionalExitHint();
        professionalExitHint->raise();
        professionalExitHint->show();
        fadeProfessionalExitHint(1.0);
        professionalExitTimeout.start();
    }
    QString professionalLastDocument;
    int professionalLastPage=-1;
    void updateProfessionalPageNavigation() {
        if(!professionalMode) return;
        const QString document=pdf.loaded() && activeDocument>=0 ? documents[activeDocument]->id : QString();
        const int page=document.isEmpty() ? -1 : pdf.pageIndex();
        if(document!=professionalLastDocument) professionalPageTimeout.stop();
        else if(page>=0 && page!=professionalLastPage && !professionalControlHeld && !professionalSpaceHeld)
            professionalPageTimeout.start();
        professionalLastDocument=document;
        professionalLastPage=page;
        updateProfessionalPageIndicator();
    }
    void updateProfessionalPageIndicator() {
        const bool show=professionalMode && pdf.loaded()
            && (professionalControlHeld || professionalSpaceHeld || professionalPageTimeout.isActive());
        if(!show) {
            if(!professionalPageIndicator || professionalPageIndicator->isHidden()) return;
            if(!professionalMode || !pdf.loaded()) { professionalPageFade->stop(); professionalPageIndicator->hide(); return; }
            if(professionalPageFade->state()!=QAbstractAnimation::Running) {
                professionalPageFade->setStartValue(professionalPageOpacity->opacity());
                professionalPageFade->setEndValue(0.0); professionalPageFade->start();
            }
            return;
        }
        if(!professionalPageIndicator) {
            professionalPageIndicator=new QLabel(scroll->viewport());
            professionalPageIndicator->setObjectName("professionalPageIndicator");
            professionalPageIndicator->setAttribute(Qt::WA_TransparentForMouseEvents);
            professionalPageIndicator->setFocusPolicy(Qt::NoFocus);
            professionalPageIndicator->setStyleSheet(professionalHintStyle);
            professionalPageOpacity=new QGraphicsOpacityEffect(professionalPageIndicator);
            professionalPageIndicator->setGraphicsEffect(professionalPageOpacity);
            professionalPageFade=new QPropertyAnimation(professionalPageOpacity,"opacity",professionalPageIndicator);
            professionalPageFade->setDuration(200);
            connect(professionalPageFade,&QPropertyAnimation::finished,this,[this]{ professionalPageIndicator->hide(); });
        }
        professionalPageFade->stop(); professionalPageOpacity->setOpacity(1.0);
        professionalPageIndicator->setText(QString("%1 / %2").arg(pdf.pageIndex()+1).arg(pdf.pageCount()));
        professionalPageIndicator->adjustSize();
        const auto viewportSize=scroll->viewport()->size();
        constexpr int margin=12;
        professionalPageIndicator->move(
            std::max(0,viewportSize.width()-professionalPageIndicator->width()-margin),
            std::max(0,viewportSize.height()-professionalPageIndicator->height()-margin));
        professionalPageIndicator->show(); professionalPageIndicator->raise();
    }
    void setProfessionalMode(bool enabled) {
        if(professionalMode==enabled) return;
        professionalMode=enabled;
        clearProfessionalExitHint();
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        settings.setValue("reading/professionalMode",enabled);
        professionalPageTimeout.stop();
        professionalLastDocument.clear();
        professionalControlHeld=enabled && QApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
        professionalSpaceHeld=false; updateProfessionalPageIndicator();
        updateProfessionalPageNavigation();
        updateToolbarVisibility();
        if(auto action=findChild<QAction*>("professionalModeAction")) {
            QSignalBlocker blocker(action); action->setChecked(enabled);
        }
        installFileMenu();
        updateOcrBar();
        syncViewActions();
    }
    int zoomWheelRemainder=0;
    Qt::WindowStates fullscreenRestoreState=Qt::WindowNoState;
    QRect fullscreenRestoreGeometry;
    QByteArray fullscreenRestoreSavedGeometry;
#ifdef Q_OS_WIN
    bool restoringMaximizedFrame=false;
    RECT fullscreenMaximizedFrame{};
    WINDOWPLACEMENT fullscreenNativePlacement{};
#endif
    void setFullscreen(bool enabled) {
        if(enabled==isFullScreen()) return;
        stopAutoScroll();
#ifdef Q_OS_WIN
        HWND hwnd=QApplication::platformName()=="windows" ? reinterpret_cast<HWND>(winId()) : nullptr;
        WindowTransitionsGuard transitions(!enabled ? hwnd : nullptr);
        if(enabled && hwnd && isMaximized()) {
            GetWindowRect(hwnd,&fullscreenMaximizedFrame);
            fullscreenNativePlacement={}; fullscreenNativePlacement.length=sizeof(WINDOWPLACEMENT);
            if(!GetWindowPlacement(hwnd,&fullscreenNativePlacement)) fullscreenNativePlacement.length=0;
        }
        QScopedValueRollback<bool> restoringFrame(restoringMaximizedFrame,!enabled && hwnd && fullscreenRestoreState.testFlag(Qt::WindowMaximized) && fullscreenNativePlacement.length!=0);
#endif
        if(enabled) {
            fullscreenRestoreState=windowState() & ~(Qt::WindowFullScreen|Qt::WindowMinimized);
            fullscreenRestoreGeometry=isMaximized() ? normalGeometry() : geometry();
            fullscreenRestoreSavedGeometry=saveGeometry();
            showFullScreen();
        } else if(fullscreenRestoreState.testFlag(Qt::WindowMaximized)) showMaximized();
        else showNormal();
        if(auto action=findChild<QAction*>("fullscreenAction")) { QSignalBlocker blocker(action); action->setChecked(enabled); }
        installFileMenu();
        if(!enabled && !fullscreenRestoreState.testFlag(Qt::WindowMaximized) && fullscreenRestoreGeometry.isValid()) setGeometry(fullscreenRestoreGeometry);
#ifdef Q_OS_WIN
        if(restoringMaximizedFrame) { auto placement=fullscreenNativePlacement; placement.showCmd=SW_SHOWMAXIMIZED; SetWindowPlacement(hwnd,&placement); }
#endif
    }
    void updateToolbarLayout() {
        if(isMinimized()) return;
        auto host=findChild<QWidget*>("toolbarHost"); if(!host) return;
        auto left=findChild<QWidget*>("toolbarLeft"),right=findChild<QWidget*>("toolbarRight"); auto center=findChild<QToolBar*>("centerTools");
        if(!left || !right || !center) return;
        left->setFixedWidth(left->layout()->sizeHint().width()+8);
        right->setFixedWidth(right->layout()->sizeHint().width()+8);
        center->setMinimumWidth(center->sizeHint().width());
        QStyleOptionToolBar option;
        option.initFrom(mainToolbar);
        const auto* style=mainToolbar->style();
        const int margin=style->pixelMetric(QStyle::PM_ToolBarItemMargin,&option,mainToolbar)
                       + style->pixelMetric(QStyle::PM_ToolBarFrameWidth,&option,mainToolbar);
        const int verticalMargin=std::max(0,margin-2);
        mainToolbar->layout()->setContentsMargins(margin,verticalMargin,margin,verticalMargin);
    }
    QList<QAction*> fileActions;
    QList<QAction*> editActions;
    QList<QAction*> viewActions;
    QList<QAction*> goActions,shortcutMenuActions,shortcutActions;
    QMenu* goMenu=nullptr;
    bool navigatingHistory=false;
    bool restoringSession=false;
    QJsonArray pendingRecoveryItems;
    QTimer* checkpointTimer=nullptr;
    QString recoveryDirectoryOverride;
    QString sessionDirectory() const { if(!recoveryDirectoryOverride.isEmpty()) return recoveryDirectoryOverride; QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); return QFileInfo(settings.fileName()).absolutePath()+"/recovery"; }
    void captureDocument() {
        if(activeDocument<0) return;
        auto& doc=*documents[activeDocument]; doc.path=source; doc.query=searchInput->text(); doc.mode=view->mode; doc.fit=view->fit; doc.scale=view->scale; doc.rotation=view->rotation;
        doc.vertical=scroll->verticalScrollBar()->value(); doc.horizontal=scroll->horizontalScrollBar()->value(); doc.scope=annotationScope->currentIndex(); doc.type=annotationTypeFilter->currentIndex(); doc.searchVisible=searchAction->isChecked(); doc.annotationsVisible=togglePanel->isChecked(); persistReading();
    }
    QLineEdit* annotationSearch=nullptr;
    QListWidget* personalBookmarks=nullptr;
    static QString readingKey(QString path) {
        QFileInfo info(path); QString canonical=info.canonicalFilePath(); if(canonical.isEmpty()) canonical=info.absoluteFilePath();
        return "files/"+QString::fromLatin1(QCryptographicHash::hash(canonical.toLower().toUtf8(),QCryptographicHash::Sha256).toHex());
    }
    void persistReading() {
        if(restoringSession || activeDocument<0 || source.isEmpty() || !pdf.loaded()) return;
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); auto& doc=*documents[activeDocument];
        QJsonObject state={{"page",pdf.pageIndex()},{"mode",int(view->mode)},{"fit",int(view->fit)},{"scale",view->scale},{"rotation",view->rotation},{"vertical",scroll->verticalScrollBar()->value()},{"horizontal",scroll->horizontalScrollBar()->value()},{"marks",doc.personalMarks}};
        settings.setValue(readingKey(source),QJsonDocument(state).toJson(QJsonDocument::Compact));
    }
    bool restoreReading() {
        if(restoringSession || activeDocument<0) return false;
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); auto state=QJsonDocument::fromJson(settings.value(readingKey(source)).toByteArray()).object();
        if(state.isEmpty()) return false;
        bool previous=updatingView; updatingView=true;
        documents[activeDocument]->personalMarks=state["marks"].toArray();
        pdf.setPage(std::clamp(state["page"].toInt(),0,std::max(0,pdf.pageCount()-1)));
        view->mode=PageView::Mode(std::clamp(state["mode"].toInt(),0,2)); view->fit=PageView::Fit(std::clamp(state["fit"].toInt(),0,3)); view->scale=std::clamp(state["scale"].toDouble(1.25),minZoom,maxZoom); view->rotation=std::clamp(state["rotation"].toInt(),0,3);
        { QSignalBlocker blocker(viewMode); viewMode->setCurrentIndex(int(view->mode)); } refresh();
        scroll->verticalScrollBar()->setValue(state["vertical"].toInt()); scroll->horizontalScrollBar()->setValue(state["horizontal"].toInt()); updatingView=previous; return true;
    }
    void refreshPersonalBookmarks() {
        if(!personalBookmarks) return;
        const QString path=activeDocument>=0 ? documents[activeDocument]->id : QString();
        const QJsonArray marks=activeDocument>=0 ? documents[activeDocument]->personalMarks : QJsonArray();
        if(personalBookmarksPath==path && personalBookmarksSnapshot==marks) return;
        QString selectedId=personalBookmarksPath==path && personalBookmarks->currentItem() ? personalBookmarks->currentItem()->data(Qt::UserRole+1).toString() : QString();
        personalBookmarksPath=path; personalBookmarksSnapshot=marks;
        QSignalBlocker blocker(personalBookmarks); personalBookmarks->clear(); if(activeDocument<0) return;
        for(auto value:documents[activeDocument]->personalMarks) { auto mark=value.toObject(); int page=mark["page"].toInt(); if(page<0 || page>=pdf.pageCount()) continue; auto item=new QListWidgetItem(QString(gpdfTr("Página %1 · %2")).arg(page+1).arg(mark["title"].toString()),personalBookmarks); item->setData(Qt::UserRole,page); item->setData(Qt::UserRole+1,mark["id"].toString()); item->setData(Qt::UserRole+2,mark["title"].toString()); }
        for(int row=0;row<personalBookmarks->count();++row) if(personalBookmarks->item(row)->data(Qt::UserRole+1).toString()==selectedId) { personalBookmarks->setCurrentRow(row); break; }
    }
    QString personalBookmarksPath;
    QJsonArray personalBookmarksSnapshot;
    void promptPersonalBookmark() { if(!pdf.loaded()) return; bool ok=false; auto title=QInputDialog::getText(this,gpdfTr("Marcador personal"),gpdfTr("Nombre:"),QLineEdit::Normal,QString(gpdfTr("Página %1")).arg(pdf.pageIndex()+1),&ok); if(ok) addPersonalBookmark(title); }
    QTabWidget* navigationPanel=nullptr;
    QListWidget* thumbnails=nullptr;
    QTreeWidget* outline=nullptr;
    QMenu* viewMenu=nullptr;
    QMenu* fileMenu=nullptr;
    QMenu* recentMenu=nullptr;
    QList<QAction*> recentActions;
    QAction* noRecentFiles=nullptr;
    QStringList recentFiles;
    ReaderToolBar* mainToolbar=nullptr;
    bool pendingSearchNext=false;
    int searchDirection=1;
    int lastSearchRow=-1;
    PdfDocument::AnnotationCopy copiedAnnotation;
#ifdef Q_OS_WIN
    HMENU nativeMenu=nullptr;
    static constexpr UINT workbenchCommand=0x7700;
    static constexpr UINT fileCommandBase=0x7100;
    static constexpr UINT editCommandBase=0x7200;
    static constexpr UINT viewCommandBase=0x7300;
    static constexpr UINT goCommandBase=0x7400;
    static constexpr UINT shortcutsCommandBase=0x7500;
    static constexpr UINT helpCommandBase=0x7600;
#endif
    QMenu* helpMenu=nullptr;
    QAction* workbenchAction=nullptr;
    QList<QAction*> helpActions;
    UpdateManager* updates=nullptr;
public:
    void startUpdateChecks() { updates->startAutomaticCheck(); }
private:
    void createHelpActions() {
        helpMenu=new QMenu(currentUiLanguage()=="es" ? QStringLiteral("A&yuda") : gpdfTr("&Ayuda"),this); helpMenu->setObjectName("helpMenu");
        updates=new UpdateManager(this);
        auto checkUpdates=helpMenu->addAction(gpdfTr("Buscar actualizaciones…"));
        checkUpdates->setObjectName("checkUpdatesAction"); helpActions.append(checkUpdates);
        connect(checkUpdates,&QAction::triggered,this,[this]{ updates->check(true); });
        auto automatic=helpMenu->addAction(gpdfTr("Buscar actualizaciones automáticamente"));
        automatic->setObjectName("automaticUpdatesAction"); automatic->setCheckable(true);
        QSettings updateSettings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        automatic->setChecked(updateSettings.value("updates/automatic",true).toBool()); helpActions.append(automatic);
        connect(automatic,&QAction::triggered,this,[this,automatic]{
            QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
            settings.setValue("updates/automatic",automatic->isChecked()); installFileMenu();
        });
        helpMenu->addSeparator();
        auto languageMenu=helpMenu->addMenu(gpdfTr("Idioma")); languageMenu->setObjectName("languageMenu");
        auto languages=new QActionGroup(this); languages->setExclusive(true);
        for(const auto& language:{QString("es"),QString("en")}) {
            auto item=languageMenu->addAction(language=="es" ? "Español" : "English");
            item->setObjectName(language=="es" ? "languageSpanishAction" : "languageEnglishAction");
            item->setCheckable(true); item->setChecked(savedUiLanguage()==language);
            languages->addAction(item); helpActions.append(item);
            connect(item,&QAction::triggered,this,[this,language,languages]{
                const bool saved=saveUiLanguage(language);
                for(auto choice:languages->actions()) choice->setChecked((choice->objectName()=="languageEnglishAction" ? "en" : "es")==savedUiLanguage());
                installFileMenu();
                if(saved) QMessageBox::information(this,gpdfTr("Idioma"),gpdfTr("El idioma se aplicará la próxima vez que inicie GPDF."));
                else QMessageBox::warning(this,gpdfTr("Idioma"),gpdfTr("No se pudo guardar el idioma."));
            });
        }
        helpMenu->addSeparator();
        auto howTo=helpMenu->addAction(currentUiLanguage()=="en" ? "How to use GPDF" : "Cómo utilizar GPDF");
        howTo->setObjectName("howToUseGpdfAction");
        helpActions.append(howTo);
        connect(howTo,&QAction::triggered,this,[this]{ showWelcome(this); });
        auto action=helpMenu->addAction(gpdfTr("Acerca de GPDF")); action->setObjectName("aboutGpdfAction");
        helpActions.append(action); addAction(action);
        connect(action,&QAction::triggered,this,[this]{
            QDialog dialog(this); dialog.setObjectName("aboutGpdfDialog"); dialog.setWindowTitle(gpdfTr("Acerca de GPDF")); dialog.resize(360,160);
            auto layout=new QVBoxLayout(&dialog);
            auto text=new QLabel(QString(gpdfTr("Grant's PDF Reader versión %1\nCreado por Lautaro Grant")).arg(GPDF_VERSION));
            text->setObjectName("aboutGpdfText"); text->setAlignment(Qt::AlignCenter); layout->addWidget(text,1);
            auto close=new QDialogButtonBox; close->addButton(gpdfTr("Cerrar"),QDialogButtonBox::AcceptRole); layout->addWidget(close);
            connect(close,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
            dialog.exec();
        });
    }
    void createFileActions() {
        fileMenu=new QMenu(gpdfTr("&Archivo"),this);
        auto action=[this](QMenu* menu,const QString& title,const QString& name,auto handler,const QKeySequence& shortcut=QKeySequence()) {
            auto item=menu->addAction(title); item->setObjectName(name); item->setShortcut(shortcut); addAction(item); fileActions.append(item);
            connect(item,&QAction::triggered,this,handler); return item;
        };
        action(fileMenu,gpdfTr("Abrir"),"openFileAction",[this]{ open(); },QKeySequence::Open);
        recentMenu=fileMenu->addMenu(gpdfTr("Abrir reciente"));
        connect(recentMenu,&QMenu::aboutToShow,this,[this]{ refreshRecentAvailability(); });
        noRecentFiles=recentMenu->addAction(gpdfTr("No hay archivos recientes")); noRecentFiles->setEnabled(false);
        for(int i=0;i<10;++i) recentActions.append(action(recentMenu,QString(),QString("recentFile%1").arg(i),[this,i]{ if(i<recentFiles.size()) openPath(recentFiles[i]); }));
        fileMenu->addSeparator();
        action(fileMenu,gpdfTr("Guardar"),"saveFileAction",[this]{ save(); },QKeySequence("Ctrl+G"));
        action(fileMenu,gpdfTr("Guardar como"),"saveAsFileAction",[this]{ saveAs(); },QKeySequence("Ctrl+Shift+G"));
        fileMenu->addSeparator();
        action(fileMenu,gpdfTr("Imprimir"),"printAction",[this]{ printDocument(false); },QKeySequence::Print);
        action(fileMenu,gpdfTr("Vista previa"),"printPreviewAction",[this]{ printDocument(true); });
        action(fileMenu,gpdfTr("Abrir la carpeta contenedora"),"openFolderAction",[this]{ if(!source.isEmpty()) {
#ifdef Q_OS_WIN
            QProcess explorer; explorer.setProgram("explorer.exe");
            explorer.setNativeArguments(QStringLiteral("/select,\"%1\"").arg(QDir::toNativeSeparators(QFileInfo(source).absoluteFilePath()))); explorer.startDetached();
#else
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(source).absolutePath()));
#endif
        } });
        action(fileMenu,gpdfTr("Propiedades…"),"propertiesAction",[this]{ showProperties(); });
        fileMenu->addSeparator();
        action(fileMenu,gpdfTr("Cerrar documento"),"closeDocumentAction",[this]{ closeDocument(); },QKeySequence("Ctrl+W"));
        action(fileMenu,gpdfTr("Salir"),"exitAction",[this]{ close(); },QKeySequence("Ctrl+Q"));
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        recentFiles=settings.value("recentFiles").toStringList(); recentFiles=recentFiles.mid(0,10); updateRecentActions(); updateFileActions();
    }
    void updateRecentActions() {
        noRecentFiles->setVisible(recentFiles.isEmpty());
        for(int i=0;i<recentActions.size();++i) {
            auto item=recentActions[i]; item->setVisible(i<recentFiles.size());
            if(i<recentFiles.size()) {
                auto path=recentFiles[i]; item->setText(QString("%1  %2").arg(i+1).arg(QFileInfo(path).fileName().replace("&","&&")));
                item->setToolTip(path); item->setEnabled(true);
            }
        }
    }
    void refreshRecentAvailability() {
        for(int i=0;i<recentFiles.size();++i) recentActions[i]->setEnabled(QFileInfo::exists(recentFiles[i]));
    }
    void rememberFile(const QString& path) {
        QString absolute=QFileInfo(path).absoluteFilePath();
        if(!recentFiles.isEmpty() && recentFiles.first()==absolute && recentActions.first()->isEnabled()) return;
        for(int i=recentFiles.size()-1;i>=0;--i) if(recentFiles[i].compare(absolute,Qt::CaseInsensitive)==0) recentFiles.removeAt(i);
        recentFiles.prepend(absolute); recentFiles=recentFiles.mid(0,10);
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("recentFiles",recentFiles);
        updateRecentActions(); installFileMenu();
    }
    void updateFileActions() {
        if(!fileMenu) return;
        for(const auto& name:{"saveFileAction","saveAsFileAction","printAction","printPreviewAction","closeDocumentAction","propertiesAction","exportAnnotationsAction"}) if(auto action=findChild<QAction*>(name)) action->setEnabled(pdf.loaded());
        findChild<QAction*>("openFolderAction")->setEnabled(pdf.loaded() && !source.isEmpty());
#ifdef Q_OS_WIN
        if(nativeMenu) for(int i=0;i<fileActions.size();++i) EnableMenuItem(nativeMenu,fileCommandBase+UINT(i),MF_BYCOMMAND|(fileActions[i]->isEnabled() ? MF_ENABLED : MF_GRAYED));
#endif
    }
    bool paintPrintedDocument(QPrinter* printer) {
        QPainter painter;
        if(!painter.begin(printer)) { error(gpdfTr("No se pudo iniciar la impresión.")); return false; }
        int first=0,last=pdf.pageCount()-1;
        if(printer->printRange()==QPrinter::CurrentPage) first=last=pdf.pageIndex();
        else if(printer->printRange()==QPrinter::PageRange) { first=std::max(0,printer->fromPage()-1); last=std::min(last,printer->toPage()-1); }
        for(int page=first;page<=last;++page) {
            if(page>first && !printer->newPage()) { painter.end(); error(gpdfTr("No se pudo imprimir la siguiente página.")); return false; }
            auto image=pdf.renderPage(page,std::clamp(printer->resolution(),72,300)/72.0);
            if(image.isNull()) { painter.end(); error(gpdfTr("No se pudo preparar una página para imprimir.")); return false; }
            auto area=printer->pageLayout().paintRectPixels(printer->resolution());
            QSizeF size=image.size(); size.scale(area.size(),Qt::KeepAspectRatio);
            QRectF target(QPointF(area.center())-QPointF(size.width()/2,size.height()/2),size);
            // QPrinter's default origin is already the printable area's top-left.
            target.translate(-area.topLeft()); painter.drawImage(target,image);
        }
        painter.end(); return true;
    }
    void printDocument(bool preview) {
        if(printDialogActive || !pdf.loaded() || !view->finishText()) return;
        QScopedValueRollback<bool> printGuard(printDialogActive,true);
        QPrinter printer(QPrinter::HighResolution); printer.setDocName(QFileInfo(source).fileName());
        auto size=pdf.pageSize(); printer.setPageOrientation(size.width()>size.height() ? QPageLayout::Landscape : QPageLayout::Portrait);
        if(preview) {
            QPrintPreviewDialog dialog(&printer,this); dialog.setWindowTitle(gpdfTr("Vista previa de impresión")); dialog.resize(1000,800);
            connect(&dialog,&QPrintPreviewDialog::paintRequested,this,[this](QPrinter* target){ paintPrintedDocument(target); }); dialog.exec();
        } else {
            QPrintDialog dialog(&printer,this); dialog.setMinMax(1,pdf.pageCount());
            dialog.setOption(QAbstractPrintDialog::PrintPageRange); dialog.setOption(QAbstractPrintDialog::PrintCurrentPage);
            if(dialog.exec()==QDialog::Accepted) paintPrintedDocument(&printer);
        }
    }
    void closeInactiveDocument(int index) {
        if(index<0 || index>=int(documents.size()) || activeDocument<0 || index==activeDocument) return;
        auto& state=*documents[index];
        if(state.stored.dirty()) {
            const auto answer=askSaveChanges();
            if(answer==QMessageBox::Cancel) return;
            if(answer==QMessageBox::Save && !state.stored.saveCopy(state.path)) {
                error(state.stored.error()); return;
            }
        }
        if(ocrRunningDocument==state.id) { ocrService->cancel(); ocrRunningDocument.clear(); }
        documents.erase(documents.begin()+index);
        if(index<activeDocument) --activeDocument;
        {
            QSignalBlocker blocker(documentTabs);
            documentTabs->removeTab(index);
            updateDocumentTabs();
        }
        saveSession();
    }
    bool closeDocument(bool transferred=false) {
        if(!pdf.loaded() || (!transferred && !confirmDiscard())) return false;
        stopAutoScroll();
        captureDocument();
        int removed=activeDocument;
        if(removed>=0 && ocrRunningDocument==documents[removed]->id) { ocrService->cancel(); ocrRunningDocument.clear(); }
        pdf.closeDocument();
        if(removed>=0) documents.erase(documents.begin()+removed);
        activeDocument=-1;
        if(!documents.empty()) { bool switched=switchDocument(std::min(removed,int(documents.size())-1)); if(switched) saveSession(); return switched; }
        source.clear(); resetSearch(); searchAction->setChecked(false); togglePanel->setChecked(false); updateOcrBar();
        view->newDocument(); view->setRotation(0); view->setFit(PageView::Manual); view->setZoom(1.25);
        viewMode->setCurrentIndex(0); view->setMode(PageView::Continuous); refresh();
        saveSession(); return true;
    }
    QTextEdit* focusedTextEditor() const {
        return qobject_cast<QTextEdit*>(QApplication::focusWidget());
    }
    void copySelection(bool noBreaks=false) {
        QString text;
        if(auto editor=focusedTextEditor()) text=editor->textCursor().selectedText().replace(QChar::ParagraphSeparator,'\n');
        else if(auto input=qobject_cast<QLineEdit*>(QApplication::focusWidget())) text=input->selectedText();
        else if(view->allTextSelected) { for(int page=0;page<pdf.pageCount();++page) { if(page) text+='\n'; text+=pdf.pageText(page); } }
        else text=pdf.selectionText(view->first,view->last);
        if(noBreaks) text=text.simplified();
        if(!text.isEmpty()) { QApplication::clipboard()->setText(text); return; }
        int index=selectedAnnotationIndex();
        if(index>=0) {
            copiedAnnotation=pdf.copyAnnotation(index);
            if(copiedAnnotation.type>=0) {
                auto data=new QMimeData; data->setText(copiedAnnotation.text); data->setData("application/x-study-pdf-annotation","1");
                QApplication::clipboard()->setMimeData(data);
                updateEditActions();
            }
        }
    }
    void selectAllText(bool wholeDocument) {
        if(auto editor=focusedTextEditor()) { editor->selectAll(); return; }
        if(auto input=qobject_cast<QLineEdit*>(QApplication::focusWidget())) { input->selectAll(); return; }
        if(!view->finishText() || !pdf.loaded()) return;
        view->resetSelection(); view->allTextSelected=wholeDocument;
        view->first=0; view->last=pdf.characterCount()-1; view->update();
    }
    void historyAction(bool redo) {
        if(auto editor=focusedTextEditor()) { if(redo) editor->redo(); else editor->undo(); return; }
        if(auto input=qobject_cast<QLineEdit*>(QApplication::focusWidget())) { if(redo) input->redo(); else input->undo(); return; }
        if(!view->finishText()) return;
        if(redo ? pdf.redo() : pdf.undo()) { view->newDocument(); refresh(); }
    }
    void createEditActions() {
        auto action=[this](const QString& title,const QString& name,auto handler,const QKeySequence& shortcut=QKeySequence()) {
            auto item=new QAction(title,this); item->setObjectName(name); item->setShortcut(shortcut); addAction(item); editActions.append(item);
            connect(item,&QAction::triggered,this,handler); return item;
        };
        auto separator=[this]{ auto item=new QAction(this); item->setSeparator(true); editActions.append(item); };
        action(gpdfTr("Deshacer"),"undoAction",[this]{ historyAction(false); },QKeySequence("Ctrl+Z"));
        action(gpdfTr("Rehacer"),"redoAction",[this]{ historyAction(true); },QKeySequence("Ctrl+Shift+Z")); separator();
        action(gpdfTr("Copiar"),"copyAction",[this]{ copySelection(); },QKeySequence::Copy);
        action(gpdfTr("Copiar texto (sin saltos de línea)"),"copyPlainAction",[this]{ copySelection(true); },QKeySequence("Ctrl+Shift+C"));
        action(gpdfTr("Pegar anotación"),"pasteAnnotationAction",[this]{
            if(auto editor=focusedTextEditor()) { editor->paste(); return; }
            if(auto input=qobject_cast<QLineEdit*>(QApplication::focusWidget())) { input->paste(); return; }
            if(!view->finishText() || copiedAnnotation.type<0 || !QApplication::clipboard()->mimeData()->hasFormat("application/x-study-pdf-annotation")) return;
            if(!pdf.pasteAnnotation(copiedAnnotation,{60,pdf.pageSize().height()-60})) error(pdf.error());
            else refresh(pdf.annotationCount()-1);
        },QKeySequence::Paste); separator();
        action(gpdfTr("Seleccionar todo"),"selectAllAction",[this]{ selectAllText(true); },QKeySequence("Ctrl+Shift+A"));
        action(gpdfTr("Seleccionar todo el texto de la página actual"),"selectPageTextAction",[this]{ selectAllText(false); });
        separator();
        action(gpdfTr("Agregar marcador personal…"),"addPersonalBookmarkAction",[this]{ promptPersonalBookmark(); },QKeySequence("Ctrl+D"));
        updateEditActions();
        connect(QApplication::clipboard(),&QClipboard::dataChanged,this,[this]{ updateEditActions(); });
        connect(qApp,&QApplication::focusChanged,this,[this]{ updateEditActions(); });
    }
    void updateEditActions() {
        if(editActions.isEmpty()) return;
        bool input=focusedTextEditor() || qobject_cast<QLineEdit*>(QApplication::focusWidget());
        bool canUndo=pdf.canUndo(),canRedo=pdf.canRedo();
        if(auto editor=focusedTextEditor()) { canUndo=editor->document()->isUndoAvailable(); canRedo=editor->document()->isRedoAvailable(); }
        if(auto line=qobject_cast<QLineEdit*>(QApplication::focusWidget())) { canUndo=line->isUndoAvailable(); canRedo=line->isRedoAvailable(); }
        // Keep shortcuts available inside text fields; those fields update their own undo state.
        editActions[0]->setEnabled(input || canUndo); editActions[1]->setEnabled(input || canRedo);
        findChild<QAction*>("pasteAnnotationAction")->setEnabled(input || (pdf.loaded() && copiedAnnotation.type>=0 && QApplication::clipboard()->mimeData()->hasFormat("application/x-study-pdf-annotation")));
#ifdef Q_OS_WIN
        if(nativeMenu) for(int i=0;i<editActions.size();++i) {
            if(editActions[i]->isSeparator()) continue;
            EnableMenuItem(nativeMenu,editCommandBase+UINT(i),MF_BYCOMMAND|(editActions[i]->isEnabled() ? MF_ENABLED : MF_GRAYED));
        }
#endif
    }
    void syncViewActions() {
        updateOcrAction();
        if(viewActions.isEmpty()) return;
        const QStringList panels={"showThumbnailsAction","showBookmarksAction","showPersonalBookmarksAction"};
        for(int i=0;i<viewActions.size();++i) {
            auto action=viewActions[i]; QSignalBlocker blocker(action);
            if(action->property("ocrPolicy").isValid()) action->setChecked(action->property("ocrPolicy").toInt()==int(ocrPolicy));
            if(action->property("fitMode").isValid()) action->setChecked(view->fit==PageView::Fit(action->property("fitMode").toInt()));
            if(action->property("pageMode").isValid()) action->setChecked(view->mode==PageView::Mode(action->property("pageMode").toInt()));
            if(action->property("rotation").isValid()) action->setChecked(view->rotation==action->property("rotation").toInt());
            if(action->objectName()=="toggleToolbarAction") action->setChecked(!mainToolbar->isHidden());
            if(action->objectName()=="focusSearch") action->setChecked(searchAction->isChecked());
            int panelIndex=panels.indexOf(action->objectName());
            if(panelIndex>=0) action->setChecked(!navigationPanel->isHidden() && navigationPanel->currentIndex()==panelIndex);
#ifdef Q_OS_WIN
            if(nativeMenu) CheckMenuItem(nativeMenu,viewCommandBase+UINT(i),MF_BYCOMMAND|(action->isChecked() ? MF_CHECKED : MF_UNCHECKED));
#endif
        }
        { QSignalBlocker blocker(zoomPercent); zoomPercent->setValue(int(std::lround((view->fit==PageView::Manual ? view->scale : view->effectiveScale)*100))); }
    }
    void fitView(PageView::Fit fit) {
        if(!view->finishText()) { syncViewActions(); return; }
        bool previous=updatingView; updatingView=true;
        view->setViewportSize(scroll->viewport()->size()); view->setFit(fit);
        scroll->verticalScrollBar()->setValue(int(view->activeRect().top()));
        updatingView=previous; syncViewActions();
    }
    void rotateView(int rotation) {
        if(!view->finishText()) { syncViewActions(); return; }
        bool previous=updatingView; updatingView=true;
        view->setRotation(rotation); scroll->verticalScrollBar()->setValue(int(view->activeRect().top()));
        updatingView=previous; syncViewActions();
    }
    void createViewActions() {
        viewMenu=new QMenu(gpdfTr("&Ver"),this); viewMenu->setObjectName("viewMenu");
        auto action=[this](QMenu* menu,const QString& title,const QString& name,auto handler,const QKeySequence& shortcut=QKeySequence()) {
            auto item=menu->addAction(title); item->setObjectName(name); item->setShortcut(shortcut); addAction(item); viewActions.append(item);
            connect(item,&QAction::triggered,this,handler); return item;
        };
        action(viewMenu,gpdfTr("Reducir"),"viewZoomOut",[this]{ zoom(-0.25); },QKeySequence("Ctrl+-"));
        auto plus=action(viewMenu,gpdfTr("Ampliar"),"viewZoomIn",[this]{ zoom(0.25); },QKeySequence("Ctrl++"));
        plus->setShortcuts({QKeySequence("Ctrl++"),QKeySequence("Ctrl+=" )});
        action(viewMenu,gpdfTr("Ampliar al 100%"),"viewActualSize",[this]{ setZoom(1.0); },QKeySequence("Ctrl+0"));
        const QStringList fitNames={gpdfTr("Ajustar al ancho"),gpdfTr("Ajustar a la página")};
        auto fits=new QActionGroup(this); fits->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
        for(int i=0;i<fitNames.size();++i) {
            auto item=action(viewMenu,fitNames[i],QString("fitMode%1").arg(i+1),[this,i](bool checked){ fitView(checked ? PageView::Fit(i+1) : PageView::Manual); });
            item->setCheckable(true); item->setProperty("fitMode",i+1); fits->addAction(item);
        }
        viewMenu->addSeparator();
        action(viewMenu,ocrLabel("Aplicar OCR","Apply OCR"),"ocrDocumentAction",[this]{ beginDocumentOcr(); })->setEnabled(false);
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        ocrPolicy=OcrPolicy(std::clamp(settings.value("ocr/policy",0).toInt(),0,2));
        auto ocrMenu=viewMenu->addMenu(ocrLabel("Configuración de OCR","OCR settings")); ocrMenu->setObjectName("ocrPolicyMenu");
        auto ocrGroup=new QActionGroup(this);
        const QStringList policies={ocrLabel("OCR automático","Automatic OCR"),ocrLabel("Aplicar siempre OCR","Always apply OCR"),ocrLabel("Deshabilitar OCR","Disable OCR")};
        for(int i=0;i<policies.size();++i) {
            auto item=action(ocrMenu,policies[i],QString("ocrPolicy%1").arg(i),[this,i]{ setOcrPolicy(OcrPolicy(i)); });
            item->setCheckable(true); item->setProperty("ocrPolicy",i); ocrGroup->addAction(item); item->setChecked(i==int(ocrPolicy));
        }
        viewMenu->addSeparator(); auto modes=viewMenu->addMenu(gpdfTr("Modo de vista")); auto modesGroup=new QActionGroup(this);
        const QStringList names={gpdfTr("Vista continua"),gpdfTr("Página individual"),gpdfTr("Dos páginas")};
        for(int i=0;i<3;++i) {
            auto item=action(modes,names[i],QString("menuPageMode%1").arg(i),[this,i]{ viewMode->setCurrentIndex(i); });
            item->setCheckable(true); item->setProperty("pageMode",i); modesGroup->addAction(item);
        }
        auto orientations=viewMenu->addMenu(gpdfTr("Orientación")); auto rotationGroup=new QActionGroup(this);
        const QStringList rotations={gpdfTr("Original"),gpdfTr("90° a la derecha"),gpdfTr("180°"),gpdfTr("90° a la izquierda")};
        for(int i=0;i<4;++i) {
            auto item=action(orientations,rotations[i],QString("viewRotation%1").arg(i),[this,i]{ rotateView(i); });
            item->setCheckable(true); item->setProperty("rotation",i); rotationGroup->addAction(item);
        }
        viewMenu->addSeparator();
        auto toolbar=action(viewMenu,gpdfTr("Mostrar barra de herramientas"),"toggleToolbarAction",[this](bool visible){ toolbarRequestedVisible=visible; updateToolbarVisibility(); syncViewActions(); });
        toolbar->setCheckable(true); toolbar->setChecked(!mainToolbar->isHidden());
        connect(mainToolbar,&QToolBar::visibilityChanged,this,[this]{ syncViewActions(); });
        syncViewActions();
    }


    quint64 navigationRevision=0;
    QString navigationDocumentId;
    int thumbnailRotation=-1,thumbnailFirst=0,thumbnailLast=-1;
    std::atomic<int> thumbnailGeneration{0};
    QSet<int> thumbnailPending,thumbnailLoaded;
    void updateNavigation() {
        if(!navigationPanel) return;
        if(!pdf.loaded()) { QSignalBlocker blocker(thumbnails); thumbnails->clear(); outline->clear(); navigationRevision=0; navigationDocumentId.clear(); ++thumbnailGeneration; thumbnailPending.clear(); thumbnailLoaded.clear(); return; }
        if(navigationPanel->isHidden()) return;
        QSignalBlocker thumbnailBlocker(thumbnails);
        quint64 revision=pdf.revision();
        const QString documentId=activeDocument>=0 ? documents[activeDocument]->id : QString();
        const bool newDocument=navigationDocumentId!=documentId || thumbnails->count()!=pdf.pageCount();
        if(newDocument || navigationRevision!=revision || thumbnailRotation!=view->rotation) {
            navigationRevision=revision; thumbnailRotation=view->rotation; ++thumbnailGeneration;
            thumbnailPending.clear();
            for(int page:thumbnailLoaded) if(auto item=thumbnails->item(page)) item->setIcon(QIcon());
            thumbnailLoaded.clear();
        }
        if(newDocument) {
            navigationDocumentId=documentId; thumbnails->clear(); outline->clear();
            for(int page=0;page<pdf.pageCount();++page) { auto item=new QListWidgetItem(QString(gpdfTr("Página %1")).arg(page+1),thumbnails); item->setSizeHint(QSize(160,220)); }
            QVector<QTreeWidgetItem*> parents;
            for(const auto& bookmark:pdf.bookmarks()) {
                while(parents.size()>bookmark.depth) parents.removeLast();
                auto item=parents.isEmpty() ? new QTreeWidgetItem(outline) : new QTreeWidgetItem(parents.last());
                item->setText(0,bookmark.title); if(bookmark.page>=0) { item->setData(0,Qt::UserRole,bookmark.page); item->setToolTip(0,QString(gpdfTr("Página %1")).arg(bookmark.page+1)); } parents.append(item);
            }
            if(outline->topLevelItemCount()==0) { auto item=new QTreeWidgetItem(outline); item->setText(0,gpdfTr("Sin marcadores en este PDF")); item->setDisabled(true); }
            outline->expandToDepth(0);
        }
        { QSignalBlocker block(thumbnails); thumbnails->setCurrentRow(pdf.pageIndex()); }
        requestThumbnails();
    }
    void requestThumbnails() {
        if(!pdf.loaded() || navigationPanel->isHidden() || navigationPanel->currentIndex()!=0 || navigationRevision!=pdf.revision()) return;
        int top=thumbnails->indexAt(QPoint(10,10)).row(); if(top<0) top=pdf.pageIndex();
        int bottom=std::min(pdf.pageCount()-1,top+std::max(2,thumbnails->height()/220)+2); top=std::max(0,top-2);
        thumbnailFirst=top; thumbnailLast=bottom;
        for(int loaded:thumbnailLoaded.values()) if(loaded<top || loaded>bottom) { if(auto item=thumbnails->item(loaded)) item->setIcon(QIcon()); thumbnailLoaded.remove(loaded); }
        for(int page=top;page<=bottom;++page) if(!thumbnailLoaded.contains(page) && !thumbnailPending.contains(page)) {
            thumbnailPending.insert(page); quint64 revision=navigationRevision; int rotation=view->rotation,generation=thumbnailGeneration; QSizeF size=pdf.pageSize(page);
            const double width=rotation%2 ? size.height() : size.width(),height=rotation%2 ? size.width() : size.height();
            if(width<=0 || height<=0) { thumbnailPending.remove(page); continue; }
            double scale=std::min(140.0/width,190.0/height); QPointer<Window> target(this);
            view->workers.start([target,revision,page,scale,rotation,generation]{
                QImage image; { std::lock_guard guard(PdfDocument::apiMutex()); if(target && target->thumbnailGeneration==generation && target->pdf.revision()==revision) image=target->pdf.renderPage(page,scale); }
                if(rotation) image=image.transformed(QTransform().rotate(rotation*90));
                if(target) QMetaObject::invokeMethod(target.data(),[target,revision,page,image,generation]{ if(!target || target->navigationRevision!=revision || target->thumbnailGeneration!=generation) return; target->thumbnailPending.remove(page); if(page<target->thumbnailFirst || page>target->thumbnailLast) return; if(auto item=target->thumbnails->item(page); item && !image.isNull()) { item->setIcon(QPixmap::fromImage(image)); target->thumbnailLoaded.insert(page); } },Qt::QueuedConnection);
            });
        }
    }
    QMenu* drawingMenu(bool pencil,QWidget* parent) {
        auto menu=new DownwardToolMenu(parent); auto panel=new QWidget; auto form=new QFormLayout(panel);
        auto colors=new ViewModeCombo; colors->setObjectName(pencil ? "penColor" : "highlightColor");
        const QStringList names={gpdfTr("Negro"),gpdfTr("Azul"),gpdfTr("Rojo"),gpdfTr("Verde"),gpdfTr("Naranja"),gpdfTr("Amarillo"),gpdfTr("Violeta"),gpdfTr("Blanco")};
        const QStringList values={"#000000","#2855b4","#cc2244","#128012","#e88810","#ffd232","#8844cc","#ffffff"};
        for(int i=0;i<names.size();++i) { QPixmap swatch(16,16); swatch.fill(QColor(values[i])); colors->addItem(QIcon(swatch),names[i],QColor(values[i])); }
        colors->setCurrentIndex(pencil ? 1 : 5); form->addRow(pencil ? gpdfTr("Color:") : gpdfTr("Color primario:"),colors);
        QComboBox* secondary=nullptr;
        if(!pencil) { secondary=new ViewModeCombo; secondary->setObjectName("secondaryHighlightColor"); for(int i=0;i<colors->count();++i) secondary->addItem(colors->itemIcon(i),colors->itemText(i),colors->itemData(i)); secondary->setCurrentIndex(4); form->addRow(gpdfTr("Color secundario:"),secondary); }
        auto opacity=new QSpinBox; opacity->setObjectName(pencil ? "penOpacity" : "highlightOpacity"); opacity->setRange(5,100); opacity->setSuffix("%"); opacity->setValue(pencil ? 100 : 80); form->addRow(gpdfTr("Opacidad:"),opacity);
        auto width=new QDoubleSpinBox; width->setObjectName("penWidth"); width->setRange(0.5,12); width->setSingleStep(0.5); width->setSuffix(" pt"); width->setValue(2); if(pencil) form->addRow(gpdfTr("Grosor:"),width); else width->deleteLater();
        auto widgetAction=new QWidgetAction(menu); widgetAction->setDefaultWidget(panel); menu->addAction(widgetAction);
        auto update=[this,pencil,colors,secondary,opacity,width](bool persist){
            QColor color=colors->currentData().value<QColor>(); color.setAlpha(int(std::lround(opacity->value()*255.0/100)));
            QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
            if(pencil) { view->penColor=color; view->penWidth=width->value(); if(persist) { settings.setValue("drawing/penColor",color); settings.setValue("drawing/penWidth",view->penWidth); } }
            else { view->highlightColor=color; view->secondaryHighlightColor=secondary->currentData().value<QColor>(); view->secondaryHighlightColor.setAlpha(color.alpha()); if(persist) { settings.setValue("drawing/highlightColor",color); settings.setValue("drawing/secondaryHighlightColor",view->secondaryHighlightColor); settings.setValue("drawing/highlightOpacity",opacity->value()); } }
            updateDrawingIcons(); view->update();
        };
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        if(!pencil && !settings.value("drawing/highlightOpacity80Migrated",false).toBool()) {
            const int previous=settings.value("drawing/highlightOpacity",80).toInt();
            if(previous==40 || previous==60) settings.setValue("drawing/highlightOpacity",80);
            settings.setValue("drawing/highlightOpacity80Migrated",true);
        }
        QColor saved=settings.value(pencil ? "drawing/penColor" : "drawing/highlightColor",pencil ? view->penColor : view->highlightColor).value<QColor>();
        for(int i=0;i<colors->count();++i) if(colors->itemData(i).value<QColor>().rgb()==saved.rgb()) colors->setCurrentIndex(i);
        opacity->setValue(pencil ? int(std::lround(saved.alphaF()*100)) : settings.value("drawing/highlightOpacity",80).toInt());
        if(pencil) width->setValue(settings.value("drawing/penWidth",2).toDouble());
        else { QColor savedSecondary=settings.value("drawing/secondaryHighlightColor",view->secondaryHighlightColor).value<QColor>(); for(int i=0;i<secondary->count();++i) if(secondary->itemData(i).value<QColor>().rgb()==savedSecondary.rgb()) secondary->setCurrentIndex(i); }
        auto changed=[update]{ update(true); };
        connect(colors,&QComboBox::currentIndexChanged,this,changed); connect(opacity,&QSpinBox::valueChanged,this,changed); if(pencil) connect(width,&QDoubleSpinBox::valueChanged,this,changed); else connect(secondary,&QComboBox::currentIndexChanged,this,changed);
        update(false);
        return menu;
    }
    void applyDarkMode(bool enabled) {
        QPalette palette=QApplication::style()->standardPalette();
        // The system's standard palette can be dark even when our light mode is selected.
        if(!enabled) {
            for(auto group:{QPalette::Active,QPalette::Inactive,QPalette::Disabled}) {
                for(auto role:{QPalette::Window,QPalette::Button,QPalette::AlternateBase}) palette.setColor(group,role,QColor("#f3f4f6"));
                for(auto role:{QPalette::Base,QPalette::Light,QPalette::ToolTipBase}) palette.setColor(group,role,Qt::white);
                for(auto role:{QPalette::WindowText,QPalette::Text,QPalette::ButtonText,QPalette::ToolTipText}) palette.setColor(group,role,QColor(group==QPalette::Disabled ? "#6b7280" : "#20252d"));
                palette.setColor(group,QPalette::Midlight,QColor("#e5e7eb"));
                palette.setColor(group,QPalette::Mid,QColor("#b8bec6"));
                palette.setColor(group,QPalette::Dark,QColor("#788694"));
                palette.setColor(group,QPalette::Shadow,QColor("#525b68"));
                palette.setColor(group,QPalette::Highlight,QColor(group==QPalette::Disabled ? "#d5dce5" : "#356fbb"));
                palette.setColor(group,QPalette::HighlightedText,group==QPalette::Disabled ? QColor("#525b68") : QColor(Qt::white));
                palette.setColor(group,QPalette::PlaceholderText,QColor("#6b7280"));
                palette.setColor(group,QPalette::Link,QColor("#245da8"));
                palette.setColor(group,QPalette::LinkVisited,QColor("#7045a0"));
                palette.setColor(group,QPalette::Accent,QColor("#356fbb"));
            }
        }
        if(enabled) {
            palette.setColor(QPalette::Window,QColor("#252b35")); palette.setColor(QPalette::WindowText,QColor("#e5e7eb")); palette.setColor(QPalette::Base,QColor("#191f28")); palette.setColor(QPalette::AlternateBase,QColor("#252b35")); palette.setColor(QPalette::Text,QColor("#e5e7eb")); palette.setColor(QPalette::Button,QColor("#303846")); palette.setColor(QPalette::ButtonText,QColor("#e5e7eb")); palette.setColor(QPalette::Highlight,QColor("#356fbb")); palette.setColor(QPalette::HighlightedText,Qt::white);
        }
        if(enabled) {
            palette.setColor(QPalette::PlaceholderText,QColor("#aeb8c7"));
            for(auto role:{QPalette::WindowText,QPalette::Text,QPalette::ButtonText}) palette.setColor(QPalette::Disabled,role,QColor("#aeb8c7"));
            palette.setColor(QPalette::Link,QColor("#8fc4ff"));
        }
        // Windows controls may use system text colors instead of the inherited palette.
        // Scope explicit colors to interface controls; PDF text retains its own color.
        // Restore the palette before removing the dark stylesheet: otherwise Qt
        // can retain the old application palette while unpolishing child widgets.
        QApplication::setPalette(palette);
        setPalette(palette);
        mainToolbar->setFlatBottom(enabled);
        setStyleSheet(enabled ?
            "QLabel, QCheckBox, QRadioButton, QGroupBox, QTabBar { color: #e5e7eb; }"
            "QToolBar, QTabWidget::pane, QWidget#personalBookmarksPanel, QDialog { background-color: #252b35; color: #e5e7eb; }"
            "QTabWidget::pane { border: 1px solid #303846; }"
            "QKeySequenceEdit, QTextBrowser, QPlainTextEdit, QTextEdit { color: #e5e7eb; background-color: #191f28; }"
            "QHeaderView::section { color: #e5e7eb; background-color: #303846; }"
            "QTabBar::tab { color: #e5e7eb; background-color: #303846; padding: 5px 8px; }"
            "QTabBar::tab:selected { background-color: #356fbb; }"
            "QLineEdit, QComboBox, QAbstractSpinBox, QAbstractItemView { color: #e5e7eb; background-color: #191f28; selection-color: white; selection-background-color: #356fbb; }"
            "QMenuBar { color: #e5e7eb; background-color: #252b35; }"
            "QMenuBar::item:selected, QMenuBar::item:pressed { background-color: #356fbb; }"
            "QPushButton, QToolButton, QMenu { color: #e5e7eb; background-color: #303846; }"
            "QMenu, QMenuBar { font-size: 12px; }"
            "QMenu::item { min-height: 22px; max-height: 22px; padding: 0px 20px; }"
            "QMenu::item:selected { background-color: #356fbb; }"
            "QScrollBar:vertical { background: #20252d; width: 14px; margin: 0; }"
            "QScrollBar:horizontal { background: #20252d; height: 14px; margin: 0; }"
            "QScrollBar::handle { background: #657184; border: 3px solid #20252d; border-radius: 6px; }"
            "QScrollBar::handle:vertical { min-height: 24px; }"
            "QScrollBar::handle:horizontal { min-width: 24px; }"
            "QScrollBar::handle:hover { background: #8895a8; }"
            "QScrollBar::handle:pressed { background: #aeb8c7; }"
            "QScrollBar::handle:disabled { background: #303846; }"
            "QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; border: none; background: none; }"
            "QScrollBar::add-page, QScrollBar::sub-page { background: #20252d; }"
            "QAbstractScrollArea::corner { background: #20252d; border: none; }"
            "QLabel:disabled, QCheckBox:disabled, QRadioButton:disabled, QPushButton:disabled, QToolButton:disabled, QComboBox:disabled, QAbstractSpinBox:disabled, QMenu::item:disabled { color: #aeb8c7; }"
            : QString());
        scroll->setStyleSheet(enabled ? "QScrollArea { background: #20252d; border: 0; }" : "QScrollArea { background: #e9edf2; border: 0; }"); view->setDarkMode(enabled); updateToolbarLayout();
        if(helpMenu) installFileMenu();
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") {
            applyNativeWindowTheme(reinterpret_cast<HWND>(winId()),enabled);
            // Installing the menu can recreate the native frame; apply again afterwards.
            QTimer::singleShot(0,this,[this]{ applyNativeWindowTheme(reinterpret_cast<HWND>(winId()),view->darkMode); });
        }
#endif
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("reading/darkMode",enabled);
    }
    void createReadingActions() {
        auto action=[this](QMenu* menu,QList<QAction*>& list,const QString& title,const QString& name,auto handler,const QString& shortcut=QString()) { auto item=menu->addAction(title); item->setObjectName(name); item->setShortcut(QKeySequence(shortcut)); addAction(item); list.append(item); connect(item,&QAction::triggered,this,handler); return item; };
        viewMenu->addSeparator();
        auto search=findChild<QAction*>("focusSearch"); search->setText(gpdfTr("Búsqueda"));
        viewMenu->addAction(search); viewActions.append(search);
        viewMenu->addAction(togglePanel); viewActions.append(togglePanel);
        action(viewMenu,viewActions,gpdfTr("Miniaturas"),"showThumbnailsAction",[this]{ navigationPanel->setVisible(navigationPanel->isHidden() || navigationPanel->currentIndex()!=0); navigationPanel->setCurrentIndex(0); updateNavigation(); });
        action(viewMenu,viewActions,gpdfTr("Marcadores del PDF"),"showBookmarksAction",[this]{ navigationPanel->setVisible(navigationPanel->isHidden() || navigationPanel->currentIndex()!=1); navigationPanel->setCurrentIndex(1); updateNavigation(); });
        action(viewMenu,viewActions,gpdfTr("Marcadores personales"),"showPersonalBookmarksAction",[this]{ navigationPanel->setVisible(navigationPanel->isHidden() || navigationPanel->currentIndex()!=2); navigationPanel->setCurrentIndex(2); refreshPersonalBookmarks(); });
        for(const auto& name:{"showThumbnailsAction","showBookmarksAction","showPersonalBookmarksAction"}) {
            auto item=findChild<QAction*>(name); item->setCheckable(true);
            connect(item,&QAction::triggered,this,[this]{ syncViewActions(); });
        }
        viewMenu->addSeparator();
        auto dark=action(viewMenu,viewActions,gpdfTr("Modo oscuro"),"darkModeAction",[this](bool enabled){ applyDarkMode(enabled); }); dark->setCheckable(true);
        auto professional=action(viewMenu,viewActions,gpdfTr("Modo profesional"),"professionalModeAction",[this](bool enabled){ setProfessionalMode(enabled); },"Ctrl+Shift+P");
        professional->setCheckable(true);
        auto fullscreen=action(viewMenu,viewActions,gpdfTr("Pantalla completa"),"fullscreenAction",[this](bool enabled){ setFullscreen(enabled); },"F11"); fullscreen->setCheckable(true);
        auto tools=findChild<QToolBar*>("editingTools");
        for(bool pencil:{true,false}) { auto button=qobject_cast<QToolButton*>(tools->widgetForAction(findChild<QAction*>(pencil ? "editTool3" : "highlightAction"))); button->setMenu(drawingMenu(pencil,button)); button->setPopupMode(QToolButton::MenuButtonPopup); }
        auto underlineButton=qobject_cast<QToolButton*>(tools->widgetForAction(findChild<QAction*>("underlineAction"))); underlineButton->setMenu(underlineMenu(underlineButton)); underlineButton->setPopupMode(QToolButton::MenuButtonPopup);
        auto primary=findChild<QAction*>("highlightAction"); primary->setShortcut(QKeySequence("Ctrl+S"));
        auto secondaryAction=new QAction(QIcon(new GpdfToolIcon(4,view->secondaryHighlightColor)),gpdfTr("Resaltar secundario"),this);
        secondaryAction->setObjectName("secondaryHighlightAction"); secondaryAction->setShortcut(QKeySequence("Ctrl+Shift+S")); addAction(secondaryAction);
        connect(secondaryAction,&QAction::triggered,this,[this]{ std::lock_guard guard(PdfDocument::apiMutex()); if(!pdf.loaded() || view->first<0 || view->last<0) return; if(!pdf.highlight(view->first,view->last,view->secondaryHighlightColor)) error(pdf.error()); else { view->resetSelection(); refresh(); } });
        tools->setMinimumWidth(tools->sizeHint().width()+16);
        updateToolbarLayout();
        action(fileMenu,fileActions,gpdfTr("Exportar anotaciones…"),"exportAnnotationsAction",[this]{ if(!view->finishText() || !pdf.loaded()) return; QString selectedFilter; auto path=QFileDialog::getSaveFileName(this,gpdfTr("Exportar anotaciones"),QFileInfo(source).completeBaseName()+"-anotaciones.md",gpdfTr("Markdown (*.md);;Texto (*.txt);;HTML (*.html)"),&selectedFilter); if(!path.isEmpty() && QFileInfo(path).suffix().isEmpty()) path+=selectedFilter.startsWith("HTML") ? ".html" : selectedFilter.startsWith(gpdfTr("Texto")) ? ".txt" : ".md"; if(!path.isEmpty()) exportAnnotationsTo(path); });
        auto exportAction=findChild<QAction*>("exportAnnotationsAction"); fileMenu->removeAction(exportAction); fileMenu->insertAction(findChild<QAction*>("propertiesAction"),exportAction);
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); dark->setChecked(settings.value("reading/darkMode",true).toBool()); applyDarkMode(dark->isChecked());
    }
    void updateDrawingIcons() {
        for(const auto& entry:QList<QPair<QString,QPair<int,QColor>>>{{"editTool3",{3,view->penColor}},{"highlightAction",{4,view->highlightColor}},{"secondaryHighlightAction",{4,view->secondaryHighlightColor}},{"underlineAction",{5,view->underlineColor}}})
            if(auto action=findChild<QAction*>(entry.first)) action->setIcon(QIcon(new GpdfToolIcon(entry.second.first,entry.second.second)));
    }
    QMenu* underlineMenu(QWidget* parent) {
        auto menu=new DownwardToolMenu(parent); auto panel=new QWidget; auto form=new QFormLayout(panel);
        auto colors=new ViewModeCombo; colors->setObjectName("underlineColor");
        const QStringList names={gpdfTr("Negro"),gpdfTr("Azul"),gpdfTr("Rojo"),gpdfTr("Verde"),gpdfTr("Naranja"),gpdfTr("Amarillo"),gpdfTr("Violeta"),gpdfTr("Blanco")};
        const QStringList values={"#000000","#2855b4","#cc2244","#128012","#e88810","#ffd232","#8844cc","#ffffff"};
        for(int i=0;i<names.size();++i) { QPixmap swatch(16,16); swatch.fill(QColor(values[i])); colors->addItem(QIcon(swatch),names[i],QColor(values[i])); }
        auto width=new QDoubleSpinBox; width->setObjectName("underlineWidth"); width->setRange(0.5,12); width->setSingleStep(0.5); width->setSuffix(" pt");
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        auto saved=settings.value("drawing/underlineColor",view->underlineColor).value<QColor>();
        colors->setCurrentIndex(1); for(int i=0;i<colors->count();++i) if(colors->itemData(i).value<QColor>().rgb()==saved.rgb()) colors->setCurrentIndex(i);
        width->setValue(settings.value("drawing/underlineWidth",1.5).toDouble());
        form->addRow(gpdfTr("Color:"),colors); form->addRow(gpdfTr("Grosor:"),width);
        auto widgetAction=new QWidgetAction(menu); widgetAction->setDefaultWidget(panel); menu->addAction(widgetAction);
        auto update=[this,colors,width](bool persist){ view->underlineColor=colors->currentData().value<QColor>(); view->underlineWidth=width->value(); if(persist) { QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.setValue("drawing/underlineColor",view->underlineColor); settings.setValue("drawing/underlineWidth",view->underlineWidth); } updateDrawingIcons(); };
        auto changed=[update]{ update(true); };
        connect(colors,&QComboBox::currentIndexChanged,this,changed); connect(width,&QDoubleSpinBox::valueChanged,this,changed); update(false); return menu;
    }
    void jumpTo(int target) {
        if(!pdf.loaded() || target<0 || target>=pdf.pageCount() || !view->finishText()) return;
        stopAutoScroll(); bool previous=updatingView; updatingView=true;
        if(pdf.setPage(target)) { view->resetSelection(); view->refreshNavigation(); refreshPanel(); scroll->verticalScrollBar()->setValue(view->mode==PageView::Continuous ? int(view->activeRect().top()) : 0); }
        updatingView=previous;
    }
    void historyNavigate(int direction) {
        if(activeDocument<0 || !view->finishText()) return;
        auto& doc=*documents[activeDocument]; int next=doc.navigationIndex+direction;
        if(next<0 || next>=doc.navigation.size()) return;
        navigatingHistory=true; doc.navigationIndex=next; jumpTo(doc.navigation[next]); navigatingHistory=false; updateGoActions();
    }
    void createGoActions() {
        goMenu=new QMenu(gpdfTr("&Ir"),this);
        auto action=[this](const QString& title,const QString& name,auto handler,const QString& shortcut) {
            auto item=goMenu->addAction(title); item->setObjectName(name); item->setShortcut(QKeySequence(shortcut)); addAction(item); goActions.append(item); connect(item,&QAction::triggered,this,handler); return item;
        };
        action(gpdfTr("Página anterior"),"goPrevious",[this]{ page(-1); },"Left");
        action(gpdfTr("Página siguiente"),"goNext",[this]{ page(1); },"Right"); goMenu->addSeparator();
        action(gpdfTr("Principio del documento"),"goFirst",[this]{ jumpTo(0); },"Ctrl+Home");
        action(gpdfTr("Final del documento"),"goLast",[this]{ jumpTo(pdf.pageCount()-1); },"Ctrl+End"); goMenu->addSeparator();
        action(gpdfTr("Atrás"),"goBack",[this]{ historyNavigate(-1); },"Alt+Shift+Left");
        action(gpdfTr("Avanzar"),"goForward",[this]{ historyNavigate(1); },"Alt+Shift+Right"); goMenu->addSeparator();
        action(gpdfTr("Ir a página…"),"goPage",[this]{ if(!pdf.loaded()) return; bool ok=false; int target=QInputDialog::getInt(this,gpdfTr("Ir a página"),gpdfTr("Página:"),pdf.pageIndex()+1,1,pdf.pageCount(),1,&ok); if(ok) jumpTo(target-1); },"Ctrl+I");
        updateGoActions();
    }
    void updateGoActions() {
        for(int i=0;i<goActions.size();++i) {
            auto action=goActions[i]; bool enabled=pdf.loaded();
            const auto name=action->objectName();
            if(name=="goFirst") enabled=enabled && pdf.pageIndex()>0;
            if(name=="goNext" || name=="goLast") enabled=enabled && (name=="goNext" && view->mode==PageView::Double ? (pdf.pageIndex()/2+1)*2<pdf.pageCount() : pdf.pageIndex()+1<pdf.pageCount());
            if(name=="goBack" || name=="goForward") {
                enabled=enabled && activeDocument>=0;
                if(enabled) { const auto& doc=*documents[activeDocument]; enabled=name=="goBack" ? doc.navigationIndex>0 : doc.navigationIndex+1<doc.navigation.size(); }
            }
            action->setEnabled(enabled);
#ifdef Q_OS_WIN
            if(nativeMenu) EnableMenuItem(nativeMenu,goCommandBase+UINT(i),MF_BYCOMMAND|(enabled ? MF_ENABLED : MF_GRAYED));
#endif
        }
    }
    void showProperties() {
        if(!pdf.loaded() || !view->finishText()) return;
        QDialog dialog(this); dialog.setObjectName("propertiesDialog"); dialog.setWindowTitle(gpdfTr("Propiedades del archivo")); dialog.resize(650,620);
        auto layout=new QVBoxLayout(&dialog); auto form=new QFormLayout;
        auto info=QFileInfo(source); auto size=pdf.pageSize();
        QVector<QPair<QString,QString>> values={{gpdfTr("Nombre"),info.fileName()},{gpdfTr("Ubicación"),info.absolutePath()},{gpdfTr("Tamaño en disco"),QString("%1 bytes (%2 MiB)").arg(info.size()).arg(info.size()/1048576.0,0,'f',2)},{gpdfTr("Páginas"),QString::number(pdf.pageCount())},{gpdfTr("Tamaño de la página actual"),QString("%1 × %2 mm").arg(size.width()*25.4/72,0,'f',1).arg(size.height()*25.4/72,0,'f',1)}};
        values+=pdf.properties();
        for(const auto& value:values) { auto field=new QLineEdit(value.second); field->setReadOnly(true); field->setToolTip(value.second); form->addRow(value.first+":",field); }
        layout->addLayout(form); auto buttons=new QDialogButtonBox(QDialogButtonBox::Close); layout->addWidget(buttons); connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject); dialog.exec();
    }
    void createShortcutActions() {
        auto extra=[this](const QString& title,const QString& name,const QString& shortcut,auto handler) {
            auto action=new QAction(title,this); action->setObjectName(name); action->setShortcut(QKeySequence(shortcut)); addAction(action); connect(action,&QAction::triggered,this,handler); return action;
        };
        auto remove=extra(gpdfTr("Eliminar anotación seleccionada"),"deleteSelectionAction","Delete",[this]{ if(!view->finishText()) return; deleteSelected(); }); editActions.append(remove);
        extra(gpdfTr("Documento siguiente"),"nextDocumentAction","Ctrl+Tab",[this]{ if(documents.size()>1) switchDocument((activeDocument+1)%int(documents.size())); });
        extra(gpdfTr("Documento anterior"),"previousDocumentAction","Ctrl+Shift+Tab",[this]{ if(documents.size()>1) switchDocument((activeDocument+int(documents.size())-1)%int(documents.size())); });
        auto confirm=extra(gpdfTr("Confirmar texto (durante edición)"),"confirmTextAction","Return",[this]{ view->finishText(); }); removeAction(confirm);
        auto cancel=extra(gpdfTr("Cancelar / detener / salir de pantalla completa"),"cancelContextAction","Esc",[this]{
            if(view->annotationDragging()) view->cancelAnnotationDrag();
            else if(autoScrollTimer->isActive()) stopAutoScroll();
            else if(view->commentVisible()) view->hideComment();
            else if(view->textEditing()) view->cancelText();
            else if(isFullScreen()) setFullscreen(false);
            clearProfessionalExitHint();
        }); removeAction(cancel);
        auto enter=extra(gpdfTr("Buscar / resultado siguiente (en Búsqueda)"),"searchEnterAction","Return",[this]{ searchEnter(); }); removeAction(enter);
        auto configure=extra(currentUiLanguage()=="es" ? QStringLiteral("A&tajos") : gpdfTr("&Atajos"),"configureShortcutsAction",{},[this]{ configureShortcuts(); }); shortcutMenuActions.append(configure);
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.beginGroup("shortcuts");
        if(!settings.value("iconToolShortcutsMigrated",false).toBool()) {
            const QHash<QString,QString> requested={{"editTool0","F1"},{"editTool1","F2"},{"editTool2","F3"},{"editTool3","F4"},{"highlightAction","Ctrl+S"},{"secondaryHighlightAction","Ctrl+Shift+S"},{"saveFileAction","Ctrl+G"},{"saveAsFileAction","Ctrl+Shift+G"},{"goPage","Ctrl+I"}};
            const QHash<QString,QString> legacyDefaults={{"highlightAction","Ctrl+H"},{"saveFileAction","Ctrl+S"},{"saveAsFileAction","Ctrl+Shift+S"},{"goPage","Ctrl+G"}};
            for(auto i=requested.cbegin();i!=requested.cend();++i)
                if(!settings.contains(i.key()) || (legacyDefaults.contains(i.key()) && settings.value(i.key()).toString()==legacyDefaults.value(i.key()))) settings.setValue(i.key(),i.value());
            settings.setValue("iconToolShortcutsMigrated",true);
        }
        // This old, invisible list action used to own F2. It must not compete with Comentario.
        settings.remove("editSelectedAnnotationAction");
        settings.remove("menuFindAction");
        if(!settings.value("eraserShortcutMigrated",false).toBool()) {
            if(settings.contains("editTool4") && settings.value("editTool4").toString().isEmpty()) settings.remove("editTool4");
            settings.setValue("eraserShortcutMigrated",true);
        }
        if(!settings.value("spanishSearchShortcutMigrated",false).toBool()) {
            if(settings.value("focusSearch","Ctrl+F").toString()=="Ctrl+F") settings.setValue("focusSearch","Ctrl+B");
            settings.setValue("spanishSearchShortcutMigrated",true);
        }
        const bool english=currentUiLanguage()=="en";
        const QHash<QString,QString> spanishDefaults={{"saveFileAction","Ctrl+G"},{"saveAsFileAction","Ctrl+Shift+G"},{"highlightAction","Ctrl+S"},{"secondaryHighlightAction","Ctrl+Shift+S"},{"focusSearch","Ctrl+B"},{"goPage","Ctrl+I"},{"toggleAnnotations","Ctrl+N"},{"underlineAction","Ctrl+U"}};
        auto languageDefaults=spanishDefaults;
        if(english) {
            languageDefaults["saveFileAction"]="Ctrl+S"; languageDefaults["saveAsFileAction"]="Ctrl+Shift+S";
            languageDefaults["highlightAction"]="Ctrl+H"; languageDefaults["secondaryHighlightAction"]="Ctrl+Shift+H";
            languageDefaults["focusSearch"]="Ctrl+F"; languageDefaults["goPage"]="Ctrl+G";
        }
        // Migrate prior defaults, preserving explicit custom assignments.
        const bool previousEnglish=settings.value("defaultsLanguage","es").toString()=="en";
        auto previousDefaults=spanishDefaults;
        if(previousEnglish) {
            previousDefaults["saveFileAction"]="Ctrl+S"; previousDefaults["saveAsFileAction"]="Ctrl+Shift+S";
            previousDefaults["highlightAction"]="Ctrl+H"; previousDefaults["secondaryHighlightAction"]="Ctrl+Shift+H";
            previousDefaults["focusSearch"]="Ctrl+F"; previousDefaults["goPage"]="Ctrl+G";
        }
        if(!settings.value("releaseShortcutsMigrated",false).toBool()) {
            previousDefaults["toggleAnnotations"]="Ctrl+A"; previousDefaults["underlineAction"]="";
        }
        for(auto i=languageDefaults.cbegin();i!=languageDefaults.cend();++i) {
            auto item=findChild<QAction*>(i.key()); item->setShortcut(QKeySequence(i.value()));
            if(settings.contains(i.key()) && settings.value(i.key()).toString()==previousDefaults.value(i.key())) settings.remove(i.key());
        }
        settings.setValue("releaseShortcutsMigrated",true);
        settings.setValue("defaultsLanguage",english ? "en" : "es");
        if(!settings.value("incrementalRotationShortcutMigrated",false).toBool()) {
            settings.remove("rotateClockwiseAction");
            settings.setValue("incrementalRotationShortcutMigrated",true);
        }
        for(auto action:findChildren<QAction*>()) {
            auto name=action->objectName();
            if(action->property("rotation").isValid()) {
                action->setShortcut(QKeySequence()); settings.remove(name); continue;
            }
            if(action->text().trimmed().isEmpty() || name.isEmpty() || name.startsWith("recentFile") || name=="menuFindAction" || name=="searchAction" || action->isSeparator()) continue;
            shortcutActions.append(action);
            const auto defaults=action->shortcuts();
            action->setProperty("defaultShortcuts",QKeySequence::listToString(defaults,QKeySequence::PortableText));
            if(name=="highlightAction" && !settings.value("highlightShortcutMigrated",false).toBool()) {
                if(settings.contains(name) && settings.value(name).toString().isEmpty()) settings.remove(name);
                settings.setValue("highlightShortcutMigrated",true);
            }
            QList<QKeySequence> keys;
            const auto primary=QKeySequence::fromString(settings.value(name,defaults.value(0).toString(QKeySequence::PortableText)).toString(),QKeySequence::PortableText);
            const auto secondary=QKeySequence::fromString(settings.value("secondary/"+name,defaults.value(1).toString(QKeySequence::PortableText)).toString(),QKeySequence::PortableText);
            // Keep the slot positions when only the second shortcut is assigned.
            if(!secondary.isEmpty()) keys={primary,secondary};
            else if(!primary.isEmpty()) keys={primary};
            action->setShortcuts(keys);
        }
    }
    void updateToolTips() {
        for(const auto& name:{"editTool0","editTool1","editTool2","editTool3","editTool4","highlightAction","underlineAction","rotateClockwiseAction"}) {
            auto action=findChild<QAction*>(name); if(!action) continue;
            QStringList keys;
            for(const auto& key:action->shortcuts()) if(!key.isEmpty()) keys.append(key.toString(QKeySequence::NativeText));
            QString tip=action->text(); if(!keys.isEmpty()) tip+=" ("+keys.join(" / ")+")";
            action->setToolTip(tip);
            auto toolbar=findChild<QToolBar*>("editingTools");
            if(auto button=qobject_cast<QToolButton*>(toolbar->widgetForAction(action))) { button->setToolTip(tip); button->setAccessibleName(action->text()); }
        }
    }
    void configureShortcuts() {
        auto orderedActions=shortcutActions;
        QCollator collator(QLocale(currentUiLanguage()=="en" ? "en_US" : "es_AR"));
        collator.setCaseSensitivity(Qt::CaseInsensitive); collator.setNumericMode(true);
        std::stable_sort(orderedActions.begin(),orderedActions.end(),[&](QAction* a,QAction* b){
            return collator.compare(a->text().remove('&'),b->text().remove('&'))<0;
        });
        QDialog dialog(this); dialog.setObjectName("shortcutsDialog"); dialog.setWindowTitle(gpdfTr("Atajos de teclado")); dialog.resize(800,650);
        auto layout=new QVBoxLayout(&dialog);
        auto table=new QTableWidget(orderedActions.size(),3); table->setObjectName("shortcutsTable");
        table->setHorizontalHeaderLabels({gpdfTr("Función"),gpdfTr("Atajo 1"),gpdfTr("Atajo 2")});
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
        QList<QKeySequenceEdit*> editors;
        for(int column=1;column<=2;++column) table->horizontalHeader()->setSectionResizeMode(column,QHeaderView::ResizeToContents);
        for(int i=0;i<orderedActions.size();++i) {
            auto item=new QTableWidgetItem(orderedActions[i]->text().remove('&'));
            item->setFlags(item->flags() & ~Qt::ItemIsEditable); table->setItem(i,0,item);
            const auto keys=orderedActions[i]->shortcuts();
            for(int slot=0;slot<2;++slot) {
                auto editor=new QKeySequenceEdit(keys.value(slot));
                editor->setClearButtonEnabled(true);
                editor->setMaximumSequenceLength(1);
                editor->setMinimumWidth(170);
                editors.append(editor); table->setCellWidget(i,slot+1,editor);
            }
        }
        layout->addWidget(table);
        auto buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel|QDialogButtonBox::RestoreDefaults); layout->addWidget(buttons);
        connect(buttons->button(QDialogButtonBox::RestoreDefaults),&QPushButton::clicked,&dialog,[&]{
            for(int i=0;i<orderedActions.size();++i) {
                const auto keys=QKeySequence::listFromString(orderedActions[i]->property("defaultShortcuts").toString(),QKeySequence::PortableText);
                editors[2*i]->setKeySequence(keys.value(0));
                editors[2*i+1]->setKeySequence(keys.value(1));
            }
        });
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
            for(int i=0;i<editors.size();++i) {
                auto key=editors[i]->keySequence();
                for(int j=0;j<i;++j) if(!key.isEmpty() && key==editors[j]->keySequence()) {
                    auto a=orderedActions[i/2]->objectName(),b=orderedActions[j/2]->objectName();
                    if((a=="confirmTextAction" && b=="searchEnterAction") || (a=="searchEnterAction" && b=="confirmTextAction")) continue;
                    // Keep the newly edited slot, regardless of the alphabetical row order.
                    const bool existingSlot=orderedActions[i/2]->shortcuts().value(i%2)==key;
                    const int owner=existingSlot ? i : j;
                    const int destination=existingSlot ? j : i;
                    QMessageBox conflict(QMessageBox::Question,gpdfTr("Atajo repetido"),
                        QString(gpdfTr("%1 ya está asignado a %2.")).arg(key.toString(QKeySequence::NativeText),table->item(owner/2,0)->text()),
                        QMessageBox::Yes|QMessageBox::No,&dialog);
                    conflict.setInformativeText(QString(gpdfTr("¿Querés reasignarlo a «%1»?")).arg(table->item(destination/2,0)->text()));
                    conflict.setDefaultButton(QMessageBox::No);
                    if(conflict.exec()!=QMessageBox::Yes) return;
                    editors[owner]->clear();
                    if(owner==i) break;
                }
            }
            QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication); settings.beginGroup("shortcuts");
            for(int i=0;i<orderedActions.size();++i) {
                auto action=orderedActions[i];
                const auto name=action->objectName();
                const auto primary=editors[2*i]->keySequence(),secondary=editors[2*i+1]->keySequence();
                QList<QKeySequence> keys;
                if(!secondary.isEmpty()) keys={primary,secondary};
                else if(!primary.isEmpty()) keys={primary};
                action->setShortcuts(keys);
                settings.setValue(name,primary.toString(QKeySequence::PortableText));
                settings.setValue("secondary/"+name,secondary.toString(QKeySequence::PortableText));
            }
            updateToolTips(); installFileMenu(); dialog.accept();
        });
        dialog.exec();
    }
    void installFileMenu() {
        if(isFullScreen() || professionalMode) {
#ifdef Q_OS_WIN
            if(QApplication::platformName()=="windows") { SetMenu(reinterpret_cast<HWND>(winId()),nullptr); DrawMenuBar(reinterpret_cast<HWND>(winId())); }
#endif
            menuBar()->hide(); return;
        }
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows" && !view->darkMode) {
            menuBar()->hide();
            HMENU root=CreateMenu(); bool ok=root!=nullptr;
            for(int i=0;i<fileActions.size();++i) fileActions[i]->setProperty("nativeCommand",fileCommandBase+UINT(i));
            for(int i=0;i<editActions.size();++i) editActions[i]->setProperty("nativeCommand",editCommandBase+UINT(i));
            for(int i=0;i<viewActions.size();++i) viewActions[i]->setProperty("nativeCommand",viewCommandBase+UINT(i));
            for(int i=0;i<goActions.size();++i) goActions[i]->setProperty("nativeCommand",goCommandBase+UINT(i));
            for(int i=0;i<shortcutMenuActions.size();++i) shortcutMenuActions[i]->setProperty("nativeCommand",shortcutsCommandBase+UINT(i));
            for(int i=0;i<helpActions.size();++i) helpActions[i]->setProperty("nativeCommand",helpCommandBase+UINT(i));
            std::function<HMENU(const QList<QAction*>&)> popupMenu=[&](const QList<QAction*>& actions)->HMENU {
                HMENU popup=CreatePopupMenu(); if(!popup) return nullptr;
                for(auto item:actions) {
                    if(!item->isVisible()) continue;
                    QString shortcut=item->property("displayShortcut").toString();
                    if(shortcut.isEmpty()) shortcut=item->shortcut().toString(QKeySequence::NativeText);
                    QString label=item->text()+(shortcut.isEmpty() ? QString() : "\t"+shortcut);
                    HMENU child=item->menu() ? popupMenu(item->menu()->actions()) : nullptr;
                    if(item->menu() && !child) { DestroyMenu(popup); return nullptr; }
                    UINT flags=item->isSeparator() ? MF_SEPARATOR : MF_STRING;
                    if(child) flags|=MF_POPUP;
                    if(item->isChecked()) flags|=MF_CHECKED;
                    if(!item->isEnabled()) flags|=MF_GRAYED;
                    auto id=child ? reinterpret_cast<UINT_PTR>(child) : UINT_PTR(item->property("nativeCommand").toUInt());
                    if(!AppendMenuW(popup,flags,id,reinterpret_cast<LPCWSTR>(label.utf16()))) {
                        if(child) DestroyMenu(child);
                        DestroyMenu(popup); return nullptr;
                    }
                }
                return popup;
            };
            auto append=[&](const QList<QAction*>& actions,const QString& title){
                if(!ok) return;
                HMENU popup=popupMenu(actions);
                if(popup && AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(popup),reinterpret_cast<LPCWSTR>(title.utf16()))) return;
                if(popup) DestroyMenu(popup);
                ok=false;
            };
            append(fileMenu->actions(),fileMenu->title());
            append(viewMenu->actions(),viewMenu->title());
            append(editActions,gpdfTr("&Editar"));
            append(goMenu->actions(),goMenu->title());
            if(ok) {
                const auto title=shortcutMenuActions.first()->text();
                ok=AppendMenuW(root,MF_STRING,shortcutsCommandBase,reinterpret_cast<LPCWSTR>(title.utf16()));
            }
            if(ok) {
                const auto title=workbenchAction->text();
                ok=AppendMenuW(root,MF_STRING,workbenchCommand,reinterpret_cast<LPCWSTR>(title.utf16()));
            }
            append(helpMenu->actions(),helpMenu->title());
            HWND hwnd=reinterpret_cast<HWND>(winId());
            if(ok && SetMenu(hwnd,root)) { auto old=nativeMenu; nativeMenu=root; updateFileActions(); updateEditActions(); syncViewActions(); DrawMenuBar(hwnd); if(old) DestroyMenu(old); return; }
            if(root) DestroyMenu(root);
            if(nativeMenu) return;
        }
        if(QApplication::platformName()=="windows" && nativeMenu) {
            auto hwnd=reinterpret_cast<HWND>(winId());
            SetMenu(hwnd,nullptr); DestroyMenu(nativeMenu); nativeMenu=nullptr; DrawMenuBar(hwnd);
        }
#endif
        menuBar()->show();
        if(!menuBar()->actions().contains(fileMenu->menuAction())) {
            menuBar()->addMenu(fileMenu); menuBar()->addMenu(viewMenu);
            auto edit=new QMenu(gpdfTr("&Editar"),this); for(auto action:editActions) edit->addAction(action); menuBar()->addMenu(edit);
            menuBar()->addMenu(goMenu); menuBar()->addAction(shortcutMenuActions.first()); menuBar()->addAction(workbenchAction); menuBar()->addMenu(helpMenu);
        }
    }
    QTimer* autoScrollTimer=nullptr;
    static constexpr int autoScrollDeadZone=12;
    QPoint autoScrollOrigin;
    NativeScrollCursor::Direction autoScrollDirection=NativeScrollCursor::Neutral;
    QTimer* scrollSyncTimer=nullptr;
    void updateAutoScrollCursor(QPoint offset) {
        const auto direction=NativeScrollCursor::directionForOffset(offset,autoScrollDeadZone);
        if(direction!=autoScrollDirection) { autoScrollDirection=direction; QApplication::changeOverrideCursor(NativeScrollCursor::cursor(direction)); }
#ifdef Q_OS_WIN
        if(QApplication::platformName()=="windows") if(auto cursor=NativeScrollCursor::handle(direction)) SetCursor(cursor);
#endif
    }
    void stopAutoScroll() {
        if(autoScrollTimer && autoScrollTimer->isActive()) { autoScrollTimer->stop(); QApplication::restoreOverrideCursor(); }
    }
    enum class OcrPolicy { Automatic, Always, Disabled };
    OcrPolicy ocrPolicy=OcrPolicy::Automatic;
    void setOcrPolicy(OcrPolicy policy) {
        if(ocrPolicy==policy) return;
        ocrPolicy=policy;
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,AppIdentity::settingsOrganization,AppIdentity::settingsApplication);
        settings.setValue("ocr/policy",int(policy));
        // Invalidate callbacks before cancelling the worker; keep recognized text.
        for(auto& state:documents) {
            ++state->ocrGeneration; state->ocrContentRevision=0;
            state->ocrRequested=false; state->ocrPrompt=false; state->ocrError.clear();
        }
        if(ocrService) ocrService->cancel();
        ocrRunningDocument.clear();
        ++searchGeneration; searchBusy=false; searchTask->stop();
        updateOcrBar(); syncViewActions();
        if(!searchInput->text().trimmed().isEmpty()) startSearch();
    }
    OcrService* ocrService=nullptr;
    QToolBar* ocrToolbar=nullptr;
    QAction* ocrOfferAction=nullptr;
    QAction* ocrOfferSeparator=nullptr;
    QLabel* ocrMessage=nullptr;
    QPushButton* ocrApply=nullptr;
    QPushButton* ocrCancel=nullptr;
    QString ocrRunningDocument;
    static QString ocrLabel(const char* es,const char* en) { return QString::fromUtf8(currentUiLanguage()=="en" ? en : es); }
    PdfDocument& documentPdf(int index) { return index==activeDocument ? pdf : documents[index]->stored; }
    bool documentOcrReady(int index) {
        if(index<0 || index>=int(documents.size())) return true;
        if(ocrPolicy==OcrPolicy::Disabled) return !documents[index]->ocrRequested;
        auto& state=*documents[index]; const auto content=documentPdf(index).contentRevision();
        if(state.ocrContentRevision!=content) {
            state.ocrContentRevision=content; state.ocrNextPage=0; state.ocrComplete=false; state.ocrError.clear();
            state.ocrSamplePage=0; state.ocrRequested=false; state.ocrPrompt=false;
            state.ocrDismissed=false; state.ocrChecked.clear(); ++state.ocrGeneration;
            state.ocrNeeded=false;
            if(ocrPolicy==OcrPolicy::Always) state.ocrRequested=true;
        }
        return state.ocrComplete || state.ocrPrompt || state.ocrDismissed;
    }
    void updateOcrAction() {
        auto action=findChild<QAction*>("ocrDocumentAction"); if(!action) return;
        const bool enabled=activeDocument>=0 && pdf.loaded() && (ocrPolicy==OcrPolicy::Disabled || documents[activeDocument]->ocrNeeded) && !documents[activeDocument]->ocrRequested;
        action->setEnabled(enabled);
#ifdef Q_OS_WIN
        if(nativeMenu) EnableMenuItem(nativeMenu,viewCommandBase+UINT(viewActions.indexOf(action)),MF_BYCOMMAND|(enabled ? MF_ENABLED : MF_GRAYED));
#endif
    }
    void updateOcrBar() {
        updateOcrAction();
        if(!ocrToolbar) return;
        const bool offer=activeDocument>=0 && ocrPolicy==OcrPolicy::Automatic && documents[activeDocument]->ocrPrompt;
        if(ocrOfferAction && ocrOfferAction->isVisible()!=offer) {
            ocrOfferAction->setVisible(offer);
            ocrOfferSeparator->setVisible(offer);
            updateToolbarLayout();
        }
        if(activeDocument<0) { ocrToolbar->hide(); return; }
        const auto& state=*documents[activeDocument];
        const bool running=state.ocrRequested && !state.ocrComplete;
        const bool failed=!state.ocrError.isEmpty();
        ocrToolbar->setVisible(!professionalMode && (running || failed));
        ocrApply->setVisible(failed);
        ocrApply->setText(ocrLabel("Reintentar OCR","Retry OCR"));
        ocrCancel->setText(running ? ocrLabel("Cancelar","Cancel") : ocrLabel("Ahora no","Not now"));
        const auto text=failed ? ocrLabel("No se pudo completar el OCR. Podés reintentarlo.","OCR could not be completed. You can try again.")
            : running ? ocrLabel("Aplicando OCR: página %1 de %2…","Applying OCR: page %1 of %2…").arg(std::clamp(state.ocrNextPage,1,pdf.pageCount())).arg(pdf.pageCount()) : QString();
        ocrMessage->setText(text); ocrMessage->setToolTip(failed ? text+"\n"+state.ocrError : text);
    }
    void beginDocumentOcr() {
        if(activeDocument<0 || !pdf.loaded()) return;
        auto& state=*documents[activeDocument];
        if((ocrPolicy!=OcrPolicy::Disabled && !state.ocrNeeded) || state.ocrRequested) return;
        state.ocrContentRevision=pdf.contentRevision();
        state.ocrPrompt=false; state.ocrDismissed=false; state.ocrRequested=true;
        state.ocrComplete=false; state.ocrNextPage=0; ++state.ocrGeneration;
        state.ocrError.clear();
        ++searchGeneration; searchBusy=false; searchTask->stop();
        updateOcrBar();
    }
    void cancelDocumentOcr() {
        if(activeDocument<0) return;
        auto& state=*documents[activeDocument];
        state.ocrPrompt=false; state.ocrRequested=false; state.ocrDismissed=true; state.ocrComplete=true; ++state.ocrGeneration;
        state.ocrError.clear();
        if(ocrRunningDocument==state.id) { ocrService->cancel(); ocrRunningDocument.clear(); }
        updateOcrBar();
        if(!searchInput->text().trimmed().isEmpty()) startSearch();
    }
    void offerDocumentOcr(int index) {
        auto& state=*documents[index];
        state.ocrNeeded=true;
        if(ocrPolicy==OcrPolicy::Always || documentPdf(index).pageCount()<=15) {
            state.ocrRequested=true; state.ocrComplete=false; state.ocrNextPage=0;
        } else { state.ocrPrompt=true; state.ocrComplete=true; }
        if(index==activeDocument) {
            updateOcrBar();
            if(state.ocrPrompt && !searchInput->text().trimmed().isEmpty()) startSearch();
        }
    }
    void showOcrProgress(int index) {
        if(index!=activeDocument) return;
        const auto& state=*documents[index];
        updateOcrBar();
        auto text=ocrLabel("Preparando texto del documento: página %1 de %2…", "Preparing document text: page %1 of %2…")
            .arg(std::clamp(state.ocrNextPage,1,pdf.pageCount())).arg(pdf.pageCount());
        if(!searchInput->text().trimmed().isEmpty()) searchStatus->setText(text);
    }
    void finishDocumentOcr(int index) {
        auto& state=*documents[index];
        if(state.ocrRequested && state.ocrError.isEmpty()) state.ocrNeeded=false;
        state.ocrComplete=true; state.ocrRequested=false;
        if(index!=activeDocument) return;
        updateOcrBar();
        if(!searchInput->text().trimmed().isEmpty()) startSearch();
    }
    void processDocumentOcr() {
        if(transferBusy || receivingTransfer) return;
        updateOcrBar();
        if(activeDocument<0 || (ocrService && ocrService->busy())) return;
        std::unique_lock lock(PdfDocument::apiMutex(),std::try_to_lock);
        if(!lock.owns_lock()) return;
        // Prioritize the visible document, then finish the other open documents.
        int target=activeDocument;
        if(ocrPolicy==OcrPolicy::Disabled) {
            // Only explicit requests may run; never sample or offer OCR here.
            if(!documents[target]->ocrRequested) {
                target=-1;
                for(int i=0;i<int(documents.size());++i) if(documents[i]->ocrRequested) { target=i; break; }
                if(target<0) return;
            }
            if(documents[target]->ocrContentRevision!=documentPdf(target).contentRevision()) {
                documents[target]->ocrRequested=false;
                return;
            }
        } else if(documentOcrReady(target)) {
            // Sampled native PDFs remain idle. Check only newly visited pages to
            // detect mixed documents without traversing the rest of the book.
            auto& active=*documents[target];
            const int page=pdf.pageIndex();
            if(!active.ocrRequested && !active.ocrPrompt && !active.ocrDismissed && active.ocrError.isEmpty() && !active.ocrChecked.contains(page)) {
                active.ocrChecked.insert(page);
                if(pdf.pageNeedsOcr(page)) offerDocumentOcr(target);
            }
            target=-1;
            for(int i=0;i<int(documents.size());++i) if(!documentOcrReady(i)) { target=i; break; }
            if(target<0) return;
        }
        auto& state=*documents[target]; auto& document=documentPdf(target);
        if(!document.loaded()) return;
        if(!state.ocrRequested) {
            if(state.ocrSamplePage>=std::min(5,document.pageCount())) { finishDocumentOcr(target); return; }
            const int page=state.ocrSamplePage++; state.ocrChecked.insert(page);
            if(document.pageNeedsOcr(page)) offerDocumentOcr(target);
            return;
        }
        // At most one isolated page per tick; close its PDFium document after use.
        for(int budget=0;budget<1;++budget) {
            if(state.ocrNextPage>=document.pageCount()) { finishDocumentOcr(target); return; }
            const int page=state.ocrNextPage++;
            if(!document.pageNeedsOcr(page)) continue;
            const auto id=state.id; const auto content=state.ocrContentRevision;
            const auto generation=state.ocrGeneration;
            const auto size=document.pageSize(page);
            const double scale=size.isEmpty() ? 1.0 : std::min(3.0,2400.0/std::max(size.width(),size.height()));
            const auto image=document.renderOcrPage(page,scale);
            showOcrProgress(target);
            ocrRunningDocument=id;
            lock.unlock();
            if(!ocrService) ocrService=new OcrService(this);
            ocrService->recognize(image,size,[this,id,content,generation,page,size](QVector<PdfDocument::OcrWord> words,QString error){
                ocrRunningDocument.clear();
                int index=-1;
                for(int i=0;i<int(documents.size());++i) if(documents[i]->id==id) { index=i; break; }
                if(index<0) return;
                auto& state=*documents[index]; auto& document=documentPdf(index);
                if(transferBusy) { state.ocrNextPage=std::min(state.ocrNextPage,page); return; }
                if(document.contentRevision()!=content || state.ocrContentRevision!=content || state.ocrGeneration!=generation || !state.ocrRequested) return;
                if(!error.isEmpty()) { state.ocrError=error; finishDocumentOcr(index); return; }
                for(auto& word:words) {
                    const auto r=word.rect;
                    const auto a=document.normalizedToPage(page,{r.left()/size.width(),1-r.bottom()/size.height()});
                    const auto b=document.normalizedToPage(page,{r.right()/size.width(),1-r.top()/size.height()});
                    word.rect=QRectF(a,b).normalized();
                }
                if(!document.applyOcr(page,words)) {
                    state.ocrError=ocrLabel("La página supera el límite de texto.", "Page exceeds text limit.");
                    finishDocumentOcr(index); return;
                }
                if(index==activeDocument) {
                    if(pdf.pageIndex()==page) view->resetSelection();
                    view->update();
                }
                // Search starts once the whole document is ready, never once per page.
                if(state.ocrNextPage>=document.pageCount()) finishDocumentOcr(index);
            });
            return;
        }
    }
    struct DocumentState {
        quint64 ocrContentRevision=0;
        int ocrNextPage=0;
        bool ocrComplete=false;
        int ocrSamplePage=0;
        bool ocrRequested=false,ocrPrompt=false,ocrDismissed=false;
        bool ocrNeeded=false;
        quint64 ocrGeneration=0;
        QSet<int> ocrChecked;
        QString ocrError;
        QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        quint64 backupRevision=0;
        bool discardOnExit=false;
        PdfDocument stored;
        QJsonArray personalMarks;
        QString path,query;
        PageView::Mode mode=PageView::Continuous;
        PageView::Fit fit=PageView::Manual;
        double scale=1.25;
        int rotation=0,vertical=0,horizontal=0,scope=0,type=0;
        bool searchVisible=false,annotationsVisible=false;
        QVector<int> navigation;
        int navigationIndex=-1;
    };
    std::vector<std::unique_ptr<DocumentState>> documents;
    int activeDocument=-1;
    bool changingTabs=false;
    QToolBar* documentToolbar=nullptr;
        DocumentTabBar* documentTabs=nullptr;
    void detachDocument(int index) {
        if(transferBusy || receivingTransfer || !switchDocument(index) || !view->finishText() || !saveSession()) return;
        QDir root(sessionDirectory()); auto manifest=SessionStore::read(root);
        auto items=manifest["documents"].toArray();
        if(index<0 || index>=items.size()) return;
        auto item=items[index].toObject();
        QDir detached(root.filePath("windows/"+QUuid::createUuid().toString(QUuid::WithoutBraces)));
        if(!QDir().mkpath(detached.absolutePath())) return;
        auto backup=item["backup"].toString();
        if(!backup.isEmpty() && !QFile::copy(root.filePath(backup),detached.filePath(backup))) return;
        manifest["documents"]=QJsonArray{item}; manifest["active"]=0;
        manifest["activeId"]=item["id"]; manifest["clean"]=false;
        if(!SessionStore::write(detached,manifest)) return;
        if(!QProcess::startDetached(QCoreApplication::applicationFilePath(),{"--detached-session="+detached.absolutePath()})) return;
        // Keep the original document until the receiving process has restored it.
        transferBusy=true; setEnabled(false);
        showDocumentTransferProgress(ocrLabel("Abriendo otra ventana…","Opening another window…"));
        auto timer=new QTimer(this); timer->setInterval(100);
        auto elapsed=std::make_shared<int>(0);
        connect(timer,&QTimer::timeout,this,[this,timer,elapsed,detached]{
            *elapsed+=timer->interval();
            if(QFileInfo::exists(detached.filePath("ready"))) {
                timer->stop(); timer->deleteLater(); clearDocumentDragFeedback(); transferBusy=false; setEnabled(true); closeDocument(true);
                if(documents.empty() && deferredExternalOpens.isEmpty()) close(); else resumeAfterDocumentTransfer();
            } else if(*elapsed>=15000) {
                timer->stop(); timer->deleteLater(); resumeAfterDocumentTransfer();
                importantWarning(ocrLabel("No se pudo confirmar la apertura de la nueva ventana. El documento sigue abierto aquí.","The new window could not be confirmed. The document is still open here."));
            }
        });
        timer->start();
    }
    void moveDocument(int from,int to) {
        if(from==to || from<0 || to<0 || from>=int(documents.size()) || to>=int(documents.size())) return;
        // The active PDF lives outside DocumentState; preserve its identity when indices move.
        auto* active=activeDocument>=0 ? documents[activeDocument].get() : nullptr;
        auto moved=std::move(documents[from]);
        documents.erase(documents.begin()+from);
        documents.insert(documents.begin()+to,std::move(moved));
        for(int i=0;i<int(documents.size());++i) if(documents[i].get()==active) { activeDocument=i; break; }
        saveSession();
    }
    void updateDocumentTabs() {
        QSignalBlocker blocker(documentTabs);
        while(documentTabs->count()>int(documents.size())) documentTabs->removeTab(documentTabs->count()-1);
        while(documentTabs->count()<int(documents.size())) documentTabs->addTab(QString());
        for(int i=0;i<int(documents.size());++i) {
            const auto& doc=*documents[i]; QString path=i==activeDocument ? source : doc.path;
            bool dirty=i==activeDocument ? pdf.dirty() : doc.stored.dirty();
            documentTabs->setTabText(i,QFileInfo(path).fileName()+(dirty ? " *" : "")); documentTabs->setTabToolTip(i,path);
        }
        documentTabs->setCurrentIndex(activeDocument);
        documentTabs->updateCloseButton(gpdfTr("Cerrar documento"));
        documentToolbar->setVisible(documents.size()>1);
        updateOcrBar();
    }
    void storeDocument() {
        if(activeDocument<0) return;
        captureDocument(); auto& doc=*documents[activeDocument];
        resetSearch(); pdf.swap(doc.stored);
    }
    bool switchDocument(int index) {
        if(index<0 || index>=int(documents.size())) return false;
        if(index==activeDocument) return true;
        if(!view->finishText()) { updateDocumentTabs(); return false; }
        stopAutoScroll();
        changingTabs=true; storeDocument(); activeDocument=index;
        auto& doc=*documents[index]; pdf.swap(doc.stored); source=doc.path;
        resetSearch(); view->newDocument(); view->mode=doc.mode; view->fit=doc.fit; view->scale=doc.scale; view->rotation=doc.rotation;
        { QSignalBlocker a(viewMode),b(annotationScope),c(annotationTypeFilter); viewMode->setCurrentIndex(int(doc.mode)); annotationScope->setCurrentIndex(doc.scope); annotationTypeFilter->setCurrentIndex(doc.type); }
        searchAction->setChecked(doc.searchVisible); togglePanel->setChecked(doc.annotationsVisible); refresh();
        updatingView=true; scroll->horizontalScrollBar()->setValue(doc.horizontal); scroll->verticalScrollBar()->setValue(doc.vertical); updatingView=false;
        searchInput->setText(doc.query); changingTabs=false; updateDocumentTabs(); return true;
    }
    PdfDocument pdf;
    PageView* view;
    QListWidget* annotations;
    QComboBox* annotationScope;
    QComboBox* annotationTypeFilter;
    QScrollArea* scroll;
    QLabel* fileDropHint=nullptr;
    QFrame* fileDropOutline=nullptr;
    static Qt::DropAction fileDropAction(const QDropEvent* event) {
        if(event->possibleActions().testFlag(Qt::CopyAction)) return Qt::CopyAction;
        if(event->possibleActions().testFlag(Qt::LinkAction)) return Qt::LinkAction;
        return Qt::IgnoreAction;
    }
    void clearFileDropHint() {
        fileDropHint->hide();
        fileDropOutline->hide();
    }
    void positionFileDropHint() {
        auto viewport=scroll->viewport();
        fileDropOutline->setGeometry(QRect(viewport->mapTo(this,QPoint()),viewport->size()));
        const QPoint center=viewport->mapTo(this,viewport->rect().center());
        fileDropHint->move(center-QPoint(fileDropHint->width()/2,fileDropHint->height()/2));
    }
    QAction* editAction=nullptr;
    QLabel* pageLabel;
    QSpinBox* pageNumber;
    QSpinBox* zoomPercent;
    QString source;
    QComboBox* viewMode;
    QAction* togglePanel;
    QWidget* searchPanel;
    QLineEdit* searchInput;
    QLabel* searchStatus;
    QListWidget* searchResults;
    QAction* searchAction;
    QTimer* searchTask;
    QTimer* searchDebounce;
    QVector<PdfDocument::SearchMatch> matches;
    QString searchQuery;
    int nextSearchPage=0;
    bool searchBusy=false;
    std::atomic<int> searchGeneration{0};
    quint64 searchRevision=0;
    bool updatingView=false;
    void error(QString value) { QMessageBox::warning(this,"GPDF",value); }
    QPointer<QMessageBox> importantWarningPopup;
    bool sessionSaveWarningShown=false;
    void importantWarning(const QString& message) {
        // Automatic checkpoints must not block or create a stack of dialogs.
        if(importantWarningPopup && importantWarningPopup->isVisible()) {
            importantWarningPopup->setText(message); importantWarningPopup->show(); importantWarningPopup->raise(); return;
        }
        auto popup=new QMessageBox(QMessageBox::Warning,"GPDF",message,QMessageBox::Ok,this);
        popup->setObjectName("importantWarning"); popup->setAttribute(Qt::WA_DeleteOnClose);
        importantWarningPopup=popup; popup->open();
    }
    bool sessionSaveFailure(const QString& message) {
        if(!sessionSaveWarningShown) { sessionSaveWarningShown=true; importantWarning(message); }
        return false;
    }
    void resetSearch() {
        searchRevision=0;
        ++searchGeneration; searchBusy=false;
        pendingSearchNext=false; lastSearchRow=-1;
        searchTask->stop(); searchDebounce->stop();
        QSignalBlocker blocker(searchInput); searchInput->clear();
        matches.clear(); searchResults->clear(); searchStatus->clear();
        view->searchPage=-1; view->searchRects.clear();
    }
    void startSearch() {
        ++searchGeneration; searchBusy=false;
        pendingSearchNext=false; lastSearchRow=-1;
        searchTask->stop(); searchDebounce->stop();
        searchQuery=searchInput->text().trimmed(); nextSearchPage=0; searchRevision=pdf.revision();
        matches.clear(); searchResults->clear(); view->searchPage=-1; view->searchRects.clear(); view->update();
        if(searchQuery.isEmpty()) { searchStatus->clear(); return; }
        if(!pdf.loaded()) { searchStatus->setText(gpdfTr("Abrir un PDF para buscar.")); return; }
        if(!documentOcrReady(activeDocument)) { showOcrProgress(activeDocument); return; }
        searchStatus->setText(gpdfTr("Buscando…")); searchTask->start();
    }
    void searchEnter(int direction=1) {
        if(searchDebounce->isActive() || searchQuery!=searchInput->text().trimmed() || searchQuery.isEmpty()) { startSearch(); return; }
        searchDirection=direction; pendingSearchNext=true; advanceSearchResult();
    }
    void advanceSearchResult() {
        if(!pendingSearchNext || matches.isEmpty()) { if(!searchBusy && !searchTask->isActive()) pendingSearchNext=false; return; }
        int target=-1;
        auto focused=QApplication::focusWidget();
        const bool resultsFocused=focused==searchResults || (focused && searchResults->isAncestorOf(focused));
        if(searchDirection<0) {
            if(resultsFocused && searchResults->currentRow()>=0) target=searchResults->currentRow()-1;
            else if(lastSearchRow>=0 && lastSearchRow<matches.size() && matches[lastSearchRow].page==pdf.pageIndex() && view->first<0 && view->last<0) target=lastSearchRow-1;
            else {
                int selectedCharacter=std::min(view->first,view->last);
                for(int i=matches.size()-1;i>=0;--i) {
                    const auto& match=matches[i];
                    if(match.page<pdf.pageIndex() || (match.page==pdf.pageIndex() &&
                       (selectedCharacter>=0 ? match.first<selectedCharacter : (match.rectangles.isEmpty() || view->deviceRect(match.rectangles.first()).top()<=scroll->verticalScrollBar()->value())))) { target=i; break; }
                }
            }
            // Wait for all results before wrapping backwards to the last match.
            if(target<0 && !searchBusy && !searchTask->isActive()) target=matches.size()-1;
        } else if(resultsFocused && searchResults->currentRow()>=0) {
            if(searchResults->currentRow()+1<matches.size()) target=searchResults->currentRow()+1;
            else if(!searchBusy && !searchTask->isActive()) target=0;
            else return;
        } else if(lastSearchRow>=0 && lastSearchRow<matches.size() && matches[lastSearchRow].page==pdf.pageIndex() && view->first<0 && view->last<0) {
            if(lastSearchRow+1<matches.size()) target=lastSearchRow+1;
        } else {
            int selectedCharacter=std::max(view->first,view->last);
            for(int i=0;i<matches.size();++i) {
                const auto& match=matches[i];
                if(match.page>pdf.pageIndex() || (match.page==pdf.pageIndex() &&
                    (selectedCharacter>=0 ? match.first>selectedCharacter : (match.rectangles.isEmpty() || view->deviceRect(match.rectangles.first()).bottom()>=scroll->verticalScrollBar()->value())))) { target=i; break; }
            }
        }
        if(target<0 && searchDirection>0 && !searchBusy && !searchTask->isActive()) target=0;
        if(target<0) return;
        pendingSearchNext=false;
        if(searchResults->currentRow()==target) showSearchResult(target); else searchResults->setCurrentRow(target);
    }
    void searchNextPage() {
        if(searchBusy) return;
        if(!documentOcrReady(activeDocument)) { showOcrProgress(activeDocument); return; }
        searchBusy=true; int generation=searchGeneration,index=nextSearchPage; QString query=searchQuery; quint64 revision=pdf.revision(); QPointer<Window> target(this);
        view->workers.start([target,generation,index,query,revision]{
            QVector<PdfDocument::SearchMatch> found;
            { std::lock_guard guard(PdfDocument::apiMutex()); if(target && target->searchGeneration==generation && target->pdf.revision()==revision) found=target->pdf.searchPage(index,query); }
            if(target) QMetaObject::invokeMethod(target.data(),[target,generation,revision,found]{ if(target && target->searchGeneration==generation) { target->searchBusy=false; if(target->pdf.revision()!=revision) { target->startSearch(); return; } target->appendSearchResults(found); } },Qt::QueuedConnection);
        });
    }
    void appendSearchResults(const QVector<PdfDocument::SearchMatch>& found) {
        for(const auto& match:found) {
            matches.append(match);
            auto item=new QListWidgetItem(QString(gpdfTr("Página %1 · %2")).arg(match.page+1).arg(match.context));
            item->setData(Qt::UserRole,QString(gpdfTr("<b>Página %1</b> · %2")).arg(match.page+1).arg(match.contextHtml));
            searchResults->addItem(item);
        }
        ++nextSearchPage;
        if(nextSearchPage>=pdf.pageCount()) {
            searchTask->stop();
            searchStatus->setText(matches.isEmpty() ? gpdfTr("Sin resultados.") : QString(gpdfTr("%1 resultados en %2 páginas.")).arg(matches.size()).arg(pdf.pageCount()));
            if(activeDocument>=0 && !documents[activeDocument]->ocrError.isEmpty())
                searchStatus->setText(searchStatus->text()+ocrLabel(" · OCR incompleto", " · OCR incomplete"));
        } else {
            searchStatus->setText(QString(gpdfTr("%1 resultados · buscando página %2 de %3…")).arg(matches.size()).arg(nextSearchPage+1).arg(pdf.pageCount()));
            searchTask->start();
        }
        advanceSearchResult();
    }
    void showSearchResult(int row) {
        if(row<0 || row>=matches.size()) return;
        if(!view->finishText()) return;
        const auto match=matches[row];
        bool previous=updatingView; updatingView=true;
        if(pdf.setPage(match.page)) {
            view->resetSelection(); view->refreshNavigation(); refreshPanel();
            view->searchPage=match.page; view->searchRects=match.rectangles;
            if(!match.rectangles.isEmpty()) {
                auto point=view->devicePoint(match.rectangles.first().center());
                scroll->ensureVisible(int(point.x()),int(point.y()),60,80);
            } else scroll->verticalScrollBar()->setValue(int(view->activeRect().top()));
            view->update();
            lastSearchRow=row;
        }
        updatingView=previous;
    }
    QMessageBox::StandardButton askSaveChanges() {
        return QMessageBox::question(this,gpdfTr("Cambios pendientes"),gpdfTr("¿Guardar los cambios antes de continuar?"),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
    }
    bool confirmDiscard() {
        if(!view->finishText()) return false;
        if(!pdf.dirty()) return true;
        const auto answer=askSaveChanges();
        if(answer==QMessageBox::Cancel) return false;
        if(answer==QMessageBox::Discard) { if(activeDocument>=0) documents[activeDocument]->discardOnExit=true; return true; }
        return save();
    }
    void documentOpened(const QString& path) {
        source=QFileInfo(path).absoluteFilePath();
        { QSignalBlocker scopeBlocker(annotationScope); annotationScope->setCurrentIndex(0); QSignalBlocker typeBlocker(annotationTypeFilter); annotationTypeFilter->setCurrentIndex(0); }
        togglePanel->setChecked(false); { QSignalBlocker blocker(annotationSearch); annotationSearch->clear(); } resetSearch(); view->newDocument();
        if(!restoreReading()) { refresh(); scroll->verticalScrollBar()->setValue(0); }
        refreshPersonalBookmarks();
        rememberFile(source);
    }
    void openPath(QString path) {
        if(path.isEmpty()) return;
        path=QFileInfo(path).absoluteFilePath();
        for(int i=0;i<int(documents.size());++i) if((i==activeDocument ? source : documents[i]->path).compare(path,Qt::CaseInsensitive)==0) {
            if(!switchDocument(i) || !view->finishText() || !pdf.diskChanged(path)) return;
            if(!confirmDiscard()) return;
            stopAutoScroll();
            documents[i]->discardOnExit=false;
            int page=pdf.pageIndex();
            if(!pdf.reload(path)) { error(pdf.error()); return; }
            pdf.setPage(std::min(page,pdf.pageCount()-1));
            resetSearch(); view->newDocument(); refresh(); refreshPersonalBookmarks(); updateDocumentTabs(); saveSession();
            return;
        }
        auto document=std::make_unique<DocumentState>();
        bool passwordRequired=false;
        if(!document->stored.open(path,{},&passwordRequired)) {
            if(!passwordRequired) { error(document->stored.error()); return; }
            bool accepted=false;
            auto password=QInputDialog::getText(this,gpdfTr("Abrir PDF"),gpdfTr("Contraseña (si corresponde):"),QLineEdit::Password,{},&accepted);
            if(!accepted) return;
            if(!document->stored.open(path,password.toUtf8())) { error(document->stored.error()); return; }
        }
        if(!view->finishText()) return;
        storeDocument(); documents.push_back(std::move(document)); activeDocument=int(documents.size())-1;
        pdf.swap(documents.back()->stored); view->mode=PageView::Continuous; view->fit=PageView::Manual; view->scale=1.25; view->rotation=0;
        { QSignalBlocker blocker(viewMode); viewMode->setCurrentIndex(0); }
        documentOpened(path);
    }
    void open() {
        auto path=QFileDialog::getOpenFileName(this,gpdfTr("Abrir PDF"),{},"PDF (*.pdf)");
        if(!path.isEmpty()) openPath(path);
    }
    bool writeTo(const QString& path) {
        if(!pdf.saveCopy(path)) { error(pdf.error()); return false; }
        source=QFileInfo(path).absoluteFilePath(); persistReading();
        if(activeDocument>=0) { documents[activeDocument]->discardOnExit=false; documents[activeDocument]->path=source; }
        refresh(selectedAnnotationIndex());
        rememberFile(source); return true;
    }
    bool save() {
        if(!view->finishText()) return false;
        if(!pdf.loaded()) return false;
        return source.isEmpty() ? saveAs() : writeTo(source);
    }
    bool saveAs() {
        if(!view->finishText()) return false;
        if(!pdf.loaded()) return false;
        auto path=QFileDialog::getSaveFileName(this,gpdfTr("Guardar como"),source.isEmpty() ? "estudio-anotado.pdf" : source,"PDF (*.pdf)");
        if(path.isEmpty()) return false;
        if(!path.endsWith(".pdf",Qt::CaseInsensitive)) path+=".pdf";
        return writeTo(path);
    }
    void changeMode(PageView::Mode mode) {
        if(!view->finishText()) { QSignalBlocker blocker(viewMode); viewMode->setCurrentIndex(int(view->mode)); return; }
        updatingView=true;
        view->setViewportSize(scroll->viewport()->size());
        view->setMode(mode);
        scroll->verticalScrollBar()->setValue(mode==PageView::Continuous ? int(view->activeRect().top()) : 0);
        scroll->horizontalScrollBar()->setValue(0);
        refreshPanel(); updatingView=false;
        view->setFocus(Qt::OtherFocusReason);
    }
    void zoom(double delta) {
        setZoom((view->fit==PageView::Manual ? view->scale : view->effectiveScale)+delta);
    }
    void setZoom(double value,QPoint anchor=QPoint(-1,-1)) {
        if(!view->finishText()) { QSignalBlocker blocker(zoomPercent); zoomPercent->setValue(int(std::lround(view->scale*100))); return; }
        QPoint focus=anchor.x()<0 ? scroll->viewport()->rect().center() : anchor;
        QPointF content=focus+QPoint(scroll->horizontalScrollBar()->value(),scroll->verticalScrollBar()->value());
        int anchorPage=view->pageAt(content);
        if(anchorPage<0) anchorPage=pdf.pageIndex();
        QRectF previousRect=view->pageRects.value(anchorPage);
        QPointF relative=previousRect.isEmpty() ? QPointF(0,0) : QPointF((content.x()-previousRect.left())/previousRect.width(),(content.y()-previousRect.top())/previousRect.height());
        updatingView=true;
        view->setFit(PageView::Manual);
        view->setZoom(std::clamp(value,minZoom,maxZoom));
        QSignalBlocker blocker(zoomPercent);
        zoomPercent->setValue(int(std::lround(view->scale*100)));
        QRectF nextRect=view->pageRects.value(anchorPage);
        scroll->verticalScrollBar()->setValue(int(nextRect.top()+relative.y()*nextRect.height()-focus.y()));
        scroll->horizontalScrollBar()->setValue(int(nextRect.left()+relative.x()*nextRect.width()-focus.x()));
        updatingView=false; syncViewActions();
    }
    void scrolling() {
        if(updatingView || view->mode!=PageView::Continuous || !view->stroke.isEmpty() || !pdf.loaded()) return;
        std::unique_lock apiLock(PdfDocument::apiMutex(),std::try_to_lock);
        if(!apiLock.owns_lock()) {
            if(!scrollSyncTimer) { scrollSyncTimer=new QTimer(this); scrollSyncTimer->setSingleShot(true); connect(scrollSyncTimer,&QTimer::timeout,this,[this]{ scrolling(); }); }
            if(!scrollSyncTimer->isActive()) scrollSyncTimer->start(25);
            return;
        }
        double position=scroll->verticalScrollBar()->value()+scroll->viewport()->height()*0.35;
        view->activate(view->closestPage(position));
    }
    void page(int delta) {
        if(!view->finishText()) return;
        int next=view->mode==PageView::Double ? (pdf.pageIndex()/2+delta)*2 : pdf.pageIndex()+delta;
        if(delta<0 && pdf.pageIndex()==0) next=0;
        if(next<0 || next>=pdf.pageCount()) return;
        updatingView=true;
        if(pdf.setPage(next)) {
            view->resetSelection(view->annotationDragging()); view->refreshNavigation(); refreshPanel();
            scroll->verticalScrollBar()->setValue(view->mode==PageView::Continuous ? int(view->activeRect().top()) : 0);
        }
        updatingView=false;
    }
    int annotationRow(int page,int index) const {
        for(int row=0;row<annotations->count();++row) {
            auto item=annotations->item(row);
            if(item->data(Qt::UserRole).toInt()==page && item->data(Qt::UserRole+1).toInt()==index) return row;
        }
        return -1;
    }
    int selectedAnnotationIndex() const {
        auto item=annotations->currentItem();
        return item && item->data(Qt::UserRole).toInt()==pdf.pageIndex() ? item->data(Qt::UserRole+1).toInt() : view->selectedAnnotation;
    }
    void selectAnnotation(int row) {
        auto item=row>=0 ? annotations->item(row) : nullptr;
        int index=item ? item->data(Qt::UserRole+1).toInt() : -1;
        int page=item ? item->data(Qt::UserRole).toInt() : pdf.pageIndex();
        if(page!=pdf.pageIndex()) {
            if(!view->finishText()) return;
            bool previous=updatingView; updatingView=true;
            if(!pdf.setPage(page)) { updatingView=previous; return; }
            view->resetSelection(); view->refresh(); refreshPanel(index);
            updatingView=previous; return;
        }
        view->selectedAnnotation=index;
        if(index>=0) { view->first=view->last=-1; view->allTextSelected=false; }
        if(editAction) editAction->setEnabled(hasAnnotationEditor(index));
        view->update();
        if(index>=0) {
            auto point=view->devicePoint(pdf.annotationRect(index).center());
            bool previous=updatingView; updatingView=true;
            scroll->ensureVisible(int(point.x()),int(point.y()),40,40);
            updatingView=previous;
        }
    }
    bool hasAnnotationEditor(int index) const {
        int type=pdf.annotationType(index);
        return (type==FPDF_ANNOT_TEXT || type==FPDF_ANNOT_FREETEXT || type==FPDF_ANNOT_UNDERLINE) && pdf.canEditAnnotation(index);
    }
    void editSelected() {
        int row=selectedAnnotationIndex();
        if(!hasAnnotationEditor(row)) return;
        if(pdf.annotationType(row)==FPDF_ANNOT_UNDERLINE) {
            QDialog dialog(this); dialog.setObjectName("underlineFormatDialog"); dialog.setWindowTitle(gpdfTr("Editar subrayado")); auto form=new QFormLayout(&dialog);
            QColor color=pdf.annotationColor(row); auto choose=new QPushButton(gpdfTr("Elegir color…")); choose->setObjectName("underlineFormatColor"); form->addRow(gpdfTr("Color:"),choose);
            auto updateSwatch=[&]{ QPixmap swatch(16,16); swatch.fill(color); choose->setIcon(QIcon(swatch)); }; updateSwatch();
            connect(choose,&QPushButton::clicked,&dialog,[&]{ auto next=QColorDialog::getColor(color,&dialog,gpdfTr("Color del subrayado"),QColorDialog::DontUseNativeDialog); if(next.isValid()) { color=next; updateSwatch(); } });
            auto width=new QDoubleSpinBox; width->setObjectName("underlineFormatWidth"); width->setRange(0.5,12); width->setSingleStep(0.5); width->setSuffix(" pt"); width->setValue(pdf.copyAnnotation(row).strokeWidth); form->addRow(gpdfTr("Grosor:"),width);
            auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel); form->addRow(buttons); connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept); connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
            if(dialog.exec()==QDialog::Accepted) { if(!pdf.formatDrawing(row,color,width->value())) error(pdf.error()); else refresh(row); } return;
        }
        bool accepted=false;
        bool freeText=pdf.annotationType(row)==FPDF_ANNOT_FREETEXT;
        auto value=studyMultilineText(this,freeText ? gpdfTr("Editar texto en la página") : gpdfTr("Editar comentario"),pdf.annotationContents(row),&accepted);
        if(!accepted) return;
        if(!pdf.editAnnotation(row,value)) { error(pdf.error()); return; }
        refresh(row);
    }
    void colorSelected() {
        int row=selectedAnnotationIndex();
        if(!pdf.canColorAnnotation(row)) return;
        auto current=pdf.annotationColor(row);
        if(!current.isValid()) current=QColor("#ffd232");
        current.setAlpha(255);
        auto color=QColorDialog::getColor(current,this,gpdfTr("Color de la anotación"),QColorDialog::DontUseNativeDialog);
        if(!color.isValid()) return;
        if(!pdf.recolorAnnotation(row,color)) { error(pdf.error()); return; }
        refresh(row);
    }
    void deleteSelected() {
        int row=selectedAnnotationIndex();
        if(!pdf.canEditAnnotation(row)) return;
        if(!pdf.removeAnnotation(row)) { error(pdf.error()); return; }
        refresh(std::min(row,pdf.annotationCount()-1));
    }
    void refresh(int selected=-1) {
        std::lock_guard guard(PdfDocument::apiMutex());
        bool previous=updatingView; updatingView=true;
#ifdef GPDF_PERF_PROBE
        QElapsedTimer profile; profile.start();
#endif
        view->refresh();
        if(searchRevision && searchRevision!=pdf.revision() && !searchInput->text().trimmed().isEmpty()) startSearch();
#ifdef GPDF_PERF_PROBE
        qInfo()<<"PERF refresh_view_ms"<<profile.nsecsElapsed()/1000000.0; profile.restart();
#endif
        refreshPanel(selected);
#ifdef GPDF_PERF_PROBE
        qInfo()<<"PERF refresh_panel_ms"<<profile.nsecsElapsed()/1000000.0;
#endif
        updatingView=previous;
    }
    quint64 annotationsRevision=0;
    bool annotationsBusy=false;
    QVector<PdfDocument::AnnotationEntry> panelEntries;
    QVector<PdfDocument::AnnotationEntry> annotationsForPanel() {
        if(annotationScope->currentIndex()==1) return pdf.pageAnnotations(pdf.pageIndex());
        if(!togglePanel->isChecked()) return pdf.pageAnnotations(pdf.pageIndex());
        if(pdf.pageCount()<=50) return pdf.documentAnnotations();
        quint64 revision=pdf.revision();
        if(annotationsRevision!=revision) { annotationsRevision=revision; annotationsBusy=false; panelEntries=pdf.pageAnnotations(pdf.pageIndex()); }
        if(!annotationsBusy) {
            annotationsBusy=true; int count=pdf.pageCount(); QPointer<Window> target(this);
            view->workers.start([target,revision,count]{
                QVector<PdfDocument::AnnotationEntry> entries;
                for(int page=0;page<count;++page) {
                    std::lock_guard guard(PdfDocument::apiMutex()); if(!target || target->pdf.revision()!=revision) return; entries+=target->pdf.pageAnnotations(page);
                }
                if(target) QMetaObject::invokeMethod(target.data(),[target,revision,entries]{ if(target && target->pdf.revision()==revision && target->annotationsRevision==revision) { target->panelEntries=entries; target->refreshPanel(target->view->selectedAnnotation); } },Qt::QueuedConnection);
            });
        }
        return panelEntries;
    }
    QVector<PdfDocument::AnnotationEntry> displayedAnnotationEntries;
    QString displayedAnnotationQuery;
    int displayedAnnotationFilter=-1,displayedAnnotationPage=-2;
    void refreshPanel(int selected=-1) {
        std::lock_guard guard(PdfDocument::apiMutex());
        updateNavigation(); refreshPersonalBookmarks();
        if(checkpointTimer && !restoringSession) checkpointTimer->start();
        if(pdf.loaded() && activeDocument>=0 && !navigatingHistory) {
            auto& doc=*documents[activeDocument];
            if(doc.navigationIndex<0 || doc.navigation[doc.navigationIndex]!=pdf.pageIndex()) {
                doc.navigation.resize(doc.navigationIndex+1); doc.navigation.append(pdf.pageIndex()); doc.navigationIndex=doc.navigation.size()-1;
            }
        }
        updateGoActions();
        updateToolbarVisibility();
        { QSignalBlocker pageBlocker(pageNumber); pageNumber->setEnabled(pdf.loaded()); pageNumber->setRange(1,std::max(1,pdf.pageCount())); pageNumber->setValue(pdf.loaded() ? pdf.pageIndex()+1 : 1); }
        pageLabel->setText(QString("/ %1  ").arg(pdf.pageCount()));
        updateProfessionalPageNavigation();
        QSignalBlocker blocker(annotations);
        auto entries=annotationsForPanel();
        auto normalized=[](QString value){ QString result; for(auto c:value.toCaseFolded().normalized(QString::NormalizationForm_D)) if(c.category()!=QChar::Mark_NonSpacing) result+=c; return result; };
        QString query=normalized(annotationSearch->text().trimmed());
        const int filter=annotationTypeFilter->currentIndex();
        const int scopePage=annotationScope->currentIndex()==1 ? pdf.pageIndex() : -1;
        // Navigation does not change the document-wide list. Retain its items and layout.
        if(entries!=displayedAnnotationEntries || query!=displayedAnnotationQuery || filter!=displayedAnnotationFilter || scopePage!=displayedAnnotationPage) {
        displayedAnnotationEntries=entries; displayedAnnotationQuery=query;
        displayedAnnotationFilter=filter; displayedAnnotationPage=scopePage;
        annotations->clear();
        for(const auto& entry:entries) {
            if(!query.isEmpty() && !normalized(entry.text).contains(query)) continue;
            if(annotationScope->currentIndex()==1 && entry.page!=pdf.pageIndex()) continue;
            if(filter==0 && entry.type!=FPDF_ANNOT_TEXT && entry.type!=FPDF_ANNOT_FREETEXT) continue;
            const int types[]={0,0,FPDF_ANNOT_TEXT,FPDF_ANNOT_FREETEXT,FPDF_ANNOT_INK,FPDF_ANNOT_HIGHLIGHT,FPDF_ANNOT_UNDERLINE};
            if(filter>=2 && entry.type!=types[filter]) continue;
            QString label;
            switch(entry.type) {
                case FPDF_ANNOT_TEXT: label=gpdfTr("Comentario"); break;
                case FPDF_ANNOT_FREETEXT: label=gpdfTr("Texto"); break;
                case FPDF_ANNOT_HIGHLIGHT: label=gpdfTr("Resaltado"); break;
                case FPDF_ANNOT_UNDERLINE: label=gpdfTr("Subrayado"); break;
                case FPDF_ANNOT_INK: label=gpdfTr("Lápiz"); break;
                default: label=gpdfTr("Anotación");
            }
            label=QString(gpdfTr("Página %1 · ")).arg(entry.page+1)+label;
            auto item=new QListWidgetItem(label+" · "+(entry.text.isEmpty() ? QString::number(entry.index+1) : entry.text),annotations);
            item->setData(Qt::UserRole,entry.page); item->setData(Qt::UserRole+1,entry.index);
            QString body=entry.text.isEmpty() ? QString::number(entry.index+1) : entry.text;
            item->setData(Qt::UserRole+2,QString("<b>%1</b> · %2").arg(label.toHtmlEscaped(),body.toHtmlEscaped().replace('\n',"<br/>")));
        }
        }
        annotations->setCurrentRow(annotationRow(pdf.pageIndex(),selected));
        selectAnnotation(annotations->currentRow());
        updateFileActions(); updateEditActions(); syncViewActions();
        updateDocumentTabs();
        setWindowTitle(pdf.loaded() ? QString("%1%2 — GPDF").arg(source.isEmpty() ? gpdfTr("Sin título") : QFileInfo(source).fileName(),pdf.dirty() ? " *" : "") : "GPDF");
    }
};
