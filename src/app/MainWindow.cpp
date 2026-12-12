#include "app/MainWindow.h"
#include "app/JobConfiguration.h"

#include <QSettings>
#include <QCryptographicHash>
#include <QDataStream>
#include <QApplication>
#include <QWidget>
#include <QWindow>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QPushButton>
#include <QMessageBox>
#include <QStatusBar>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QFileInfo>
#include <QDir>
#include <QDialog>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QAbstractSpinBox>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QComboBox>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QProgressBar>
#include <QDateTime>
#include <QDesktopServices>
#include <QDebug>
#include <QTimer>
#include <QSignalBlocker>
#include <algorithm>
#include "ui/ProjectPanel.h"
#include "ui/PreviewPanel.h"
#include "ui/ParamsPanel.h"
#include "ui/Toolbar.h"
#include "ui/UiAssets.h"
#include "ui/StyleTokens.h"
#include "ui/TaskStatusBar.h"
#include "ui/FileDialogUtils.h"
#include "i18n/AppLocalization.h"
#include "update/UpdateManager.h"

#include "core/RawImageLoader.h"
#include "core/ImageExporter.h"
#include "workers/MaskPreviewWorker.h"
#include "workers/ExportWorker.h"
#include "workers/ProcessingWorker.h"
#include "workers/QuickPreviewWorker.h"
#include "workers/HistoryPreviewWorker.h"

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QCoreApplication::translate("Nebulens", "Nebulens — 星空影像工作台"));
    resize(1400, 900);
    setMinimumSize(920, 540);
    setAcceptDrops(true);

    setupCentralWidget();
    m_updateManager = new UpdateManager(this);
    setupMenuBar();
    setupStatusBar();
    setupConnections();
    qApp->installEventFilter(this);

    QSettings settings("StarProcessor", "App");
    const int storedScene = settings.value(
        "ui/processingScene",
        static_cast<int>(ProcessingScene::Nightscape)).toInt();
    activateScene(
        static_cast<ProcessingScene>(std::clamp(storedScene, 0, 5)),
        !settings.contains("stackMethod"));

    connect(m_updateManager, &UpdateManager::statusMessage,
            this, [this](const QString& message, int timeoutMs) {
                statusBar()->showMessage(message, timeoutMs);
            });
    m_updateManager->scheduleAutomaticCheck();

    statusBar()->showMessage(QCoreApplication::translate(
        "Nebulens", "拖入 RAW 文件，或点击「选择文件」"));
}

void MainWindow::importFiles(const QStringList& paths) {
    if (!paths.isEmpty() && !processingActive()) m_projectPanel->addFiles(paths);
}

void MainWindow::selectStartupScene(ProcessingScene scene) {
    activateScene(scene);
}

void MainWindow::selectStartupInspectorOutput() {
    selectStartupWorkflowStage(WorkflowStage::Output);
}

void MainWindow::selectStartupWorkflowStage(WorkflowStage stage) {
    m_workflowRail->setCurrentStage(stage, true);
}

void MainWindow::loadStartupHistory(const QString& path) {
    selectStartupInspectorOutput();
    QTimer::singleShot(0, this, [this, path]() {
        loadRecentResultPreview(path);
    });
}

MainWindow::~MainWindow() {
    if (qApp) qApp->removeEventFilter(this);
    if (m_quickPreviewWorker && m_quickPreviewWorker->isRunning()) {
        m_quickPreviewWorker->requestCancel();
        m_quickPreviewWorker->wait();
    }
    // 等待 ProcessingWorker 真正结束（无超时，避免销毁运行中的线程）
    if (m_worker && m_worker->isRunning()) {
        m_worker->requestCancel();
        m_worker->wait();
    }
    if (m_exportWorker && m_exportWorker->isRunning()) {
        m_exportWorker->requestCancel();
        m_exportWorker->wait();
    }
    if (m_historyPreviewWorker && m_historyPreviewWorker->isRunning()) {
        m_historyPreviewWorker->requestInterruption();
        m_historyPreviewWorker->wait();
    }
    if (m_maskPreviewWorker) {
        m_maskPreviewWorker->requestInterruption();
        m_maskPreviewWorker->wait();
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_sceneActive) m_paramsPanel->saveCurrentSettings();
    QMainWindow::closeEvent(event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (!processingActive() && !FileDialogUtils::droppedRawFiles(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (processingActive()) {
        event->ignore();
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "处理中不能修改素材"), 3000);
        return;
    }
    const QStringList filePaths = FileDialogUtils::droppedRawFiles(event->mimeData());
    if (!filePaths.isEmpty()) {
        importFiles(filePaths);
        event->acceptProposedAction();
        statusBar()->showMessage(
            QCoreApplication::translate("Nebulens", "拖放导入 %1 个文件").arg(filePaths.size()),
            5000
        );
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    // During a job focus can move to a disabled control. Reserve the same
    // shortcut for the window until the completion callback unlocks it.
    if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) &&
        m_startAction && !QApplication::activeModalWidget() && !QApplication::activePopupWidget()) {
        const auto* key = static_cast<QKeyEvent*>(event);
        const auto* widget = qobject_cast<QWidget*>(watched);
        const bool ours = watched == windowHandle() || (widget && widget->window() == this);
        if (ours && key->modifiers() == Qt::ControlModifier &&
            (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            event->accept();
            if (event->type() == QEvent::KeyPress && !key->isAutoRepeat() && m_startAction->isEnabled())
                m_startAction->trigger();
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress &&
        handleSingleKeyShortcut(static_cast<QKeyEvent*>(event))) {
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    if (handleSingleKeyShortcut(event)) {
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

bool MainWindow::handleSingleKeyShortcut(QKeyEvent* event) {
    if (QApplication::activeModalWidget() ||
        QApplication::activePopupWidget()) {
        return false;
    }
    QWidget* focused = QApplication::focusWidget();
    const bool interactiveControl = qobject_cast<QLineEdit*>(focused) ||
        qobject_cast<QPlainTextEdit*>(focused) ||
        qobject_cast<QTextEdit*>(focused) ||
        qobject_cast<QAbstractSpinBox*>(focused) ||
        qobject_cast<QAbstractButton*>(focused) ||
        qobject_cast<QAbstractItemView*>(focused) ||
        qobject_cast<QAbstractSlider*>(focused) ||
        qobject_cast<QComboBox*>(focused);
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool commandModifier = modifiers.testFlag(Qt::ControlModifier) ||
        modifiers.testFlag(Qt::MetaModifier) ||
        modifiers.testFlag(Qt::AltModifier);
    if (interactiveControl || commandModifier) {
        return false;
    }

    switch (event->key()) {
    case Qt::Key_F:
        m_previewPanel->fitToView();
        return true;
    case Qt::Key_1:
        m_previewPanel->resetZoom();
        return true;
    case Qt::Key_B:
        if (modifiers.testFlag(Qt::ShiftModifier)) {
            m_previewPanel->showSplitComparison();
        } else {
            m_previewPanel->cycleComparisonMode();
        }
        return true;
    case Qt::Key_M:
        m_previewPanel->toggleMaskOverlay();
        return true;
    case Qt::Key_R:
        if (m_previewPanel->isShowingHistoryResult()) statusBar()->clearMessage();
        showBestAvailableResult();
        return true;
    case Qt::Key_G:
        if (!processingActive() && quickPreviewEligible()) m_previewPanel->beginPointSelection();
        return true;
    case Qt::Key_BracketLeft:
        m_previewPanel->adjustMaskBrushSize(-4);
        return true;
    case Qt::Key_BracketRight:
        m_previewPanel->adjustMaskBrushSize(4);
        return true;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        m_previewPanel->zoomIn();
        return true;
    case Qt::Key_Minus:
        m_previewPanel->zoomOut();
        return true;
    case Qt::Key_Space:
        if (!processingActive()) m_projectPanel->toggleSelectedExclusion();
        return true;
    case Qt::Key_Escape:
        m_previewPanel->cancelInteractiveMode();
        return true;
    default:
        return false;
    }
}

void MainWindow::setupCentralWidget() {
    auto* centralWidget = new QWidget(this);
    setCentralWidget(centralWidget);

    auto* mainLayout = new QVBoxLayout(centralWidget);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // 顶部工具栏
    m_toolbar = new Toolbar(this);
    mainLayout->addWidget(m_toolbar);

    auto* workspace = new QWidget(centralWidget);
    workspace->setObjectName(QStringLiteral("mainWorkspace"));
    auto* workspaceLayout = new QHBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(0);

    m_workflowRail = new WorkflowRail(workspace);
    workspaceLayout->addWidget(m_workflowRail);

    // The image canvas keeps the largest share; the filmstrip is part of
    // the editor column instead of competing with it as a left panel.
    m_contentSplitter = new QSplitter(Qt::Horizontal, workspace);
    m_contentSplitter->setHandleWidth(1);

    auto* editorColumn = new QWidget(m_contentSplitter);
    editorColumn->setObjectName(QStringLiteral("editorColumn"));
    auto* editorLayout = new QVBoxLayout(editorColumn);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);

    m_previewPanel = new PreviewPanel(editorColumn);
    editorLayout->addWidget(m_previewPanel, 1);

    m_projectPanel = new ProjectPanel(editorColumn);
    editorLayout->addWidget(m_projectPanel);
    m_contentSplitter->addWidget(editorColumn);

    m_paramsPanel = new ParamsPanel(m_contentSplitter);
    m_paramsPanel->setMinimumWidth(StyleTokens::Layout::kRightPanelMinimumWidth);
    m_paramsPanel->setMaximumWidth(StyleTokens::Layout::kRightPanelMaximumWidth);
    m_contentSplitter->addWidget(m_paramsPanel);

    QSettings settings("StarProcessor", "App");
    m_panelWidthCustomized = settings.contains("ui/rightPanelWidth");
    const int rightWidth = std::clamp(
        settings.value("ui/rightPanelWidth",
                       StyleTokens::Layout::kRightPanelWidth).toInt(),
        StyleTokens::Layout::kRightPanelMinimumWidth,
        StyleTokens::Layout::kRightPanelMaximumWidth);
    m_contentSplitter->setSizes({960, rightWidth});
    m_contentSplitter->setStretchFactor(0, 1);
    m_contentSplitter->setStretchFactor(1, 0);
    connect(m_contentSplitter, &QSplitter::splitterMoved,
            this, [this](int, int) {
                m_panelWidthCustomized = true;
                const QList<int> sizes = m_contentSplitter->sizes();
                if (sizes.size() != 2) return;
                QSettings settings("StarProcessor", "App");
                settings.setValue("ui/rightPanelWidth", sizes[1]);
            });
    workspaceLayout->addWidget(m_contentSplitter, 1);
    mainLayout->addWidget(workspace, 1);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (!m_contentSplitter || m_panelWidthCustomized) return;
    const int right = std::clamp(width() - 704, StyleTokens::Layout::kRightPanelMinimumWidth,
                                 StyleTokens::Layout::kRightPanelWidth);
    m_contentSplitter->setSizes({std::max(1, m_contentSplitter->width() - right - 1), right});
}

QString MainWindow::sceneName() const {
    switch (m_scene) {
    case ProcessingScene::SingleFrame:
        return QCoreApplication::translate("Nebulens", "单张精修");
    case ProcessingScene::Nightscape:
        return QCoreApplication::translate("Nebulens", "银河星景");
    case ProcessingScene::DeepSky:
        return QCoreApplication::translate("Nebulens", "深空天体");
    case ProcessingScene::SkyGround:
        return QCoreApplication::translate("Nebulens", "天地分离");
    case ProcessingScene::StarTrail:
        return QCoreApplication::translate("Nebulens", "星轨合成");
    case ProcessingScene::Timelapse:
        return QCoreApplication::translate("Nebulens", "延时序列");
    }
    return QString();
}

int MainWindow::requiredFrameCount() const {
    return scenePolicy(m_scene).minimumFrames;
}

void MainWindow::activateScene(ProcessingScene scene, bool resetParameters) {
    if (processingActive()) return;
    const bool changed = !m_sceneActive || m_scene != scene;
    if (changed && m_sceneActive) {
        auto& last = m_views[m_scene];
        last.mask = std::move(m_mask);
        last.stage = m_workflowRail->currentStage();
        last.viewingResult = m_previewPanel->isShowingResult();
        last.preview = m_lastValidResultPreview;
        last.key = m_lastValidResultPreviewKey;
    }
    m_switchingScene = true;
    m_scene = scene;
    m_sceneActive = true;

    if (changed) {
        cancelPendingCanvasLoads();
        cancelQuickPreview(false);
        m_previewPanel->clearMaskOverlay();
        m_previewPanel->clearSelectedPoint();
        auto& next = m_views[scene];
        m_mask = std::move(next.mask);
        m_maskOverlaySourceFile.clear();
        m_lastValidResultPreview = next.preview;
        m_lastValidResultPreviewKey = next.key;
        if (m_previewPanel->isShowingResult() || m_previewPanel->isShowingHistoryResult())
            m_previewPanel->loadImage(m_projectPanel->currentFilePath());
        m_previewPanel->setResultAvailable(!next.preview.isNull(), false);
        m_paramsPanel->applySceneProfile(scene, resetParameters);
    }
    m_projectPanel->setScene(scene);
    m_toolbar->setScene(scene);
    m_workflowRail->setScene(scene);
    if (changed) {
        m_workflowRail->setCurrentStage(m_views[scene].stage, true);
        discardEditedMaskForDifferentReference();
        syncMaskOverlay();
        const auto it = m_reports.find(scene);
        const auto report = it == m_reports.end() ? ProcessingReport{} : it->second;
        m_paramsPanel->setProcessingReport(report.summary, report.details, report.path);
    }
    m_switchingScene = false;
    for (WorkflowStage stage : {
             WorkflowStage::Alignment, WorkflowStage::Stacking,
             WorkflowStage::Adjustment, WorkflowStage::Output}) {
        m_workflowRail->setStageComplete(stage, false);
        m_workflowRail->setStageWarning(stage, false);
    }
    QSettings("StarProcessor", "App").setValue(
        "ui/processingScene", static_cast<int>(scene));
    handleProcessingParametersChanged();
    if (changed && m_views[scene].viewingResult && !m_lastValidResultPreview.isNull())
        showBestAvailableResult();
}

void MainWindow::updateProjectReadiness() {
    if (!m_sceneActive || m_resettingProject) return;
    const QStringList included = m_projectPanel->includedFilePaths();
    const int count = included.size();
    const bool excludedSelection = m_scene == ProcessingScene::SingleFrame &&
        !m_projectPanel->currentFilePath().isEmpty() &&
        !included.contains(m_projectPanel->currentFilePath());
    const int required = requiredFrameCount();
    const bool calibrationReady = m_scene != ProcessingScene::DeepSky ||
        m_paramsPanel->deepSkyCalibrationInputsComplete();
    const auto calibrationSummary = [](const QStringList& paths,
                                       const QString& master) {
        if (!master.isEmpty()) return QStringLiteral("Master");
        if (!paths.isEmpty()) {
            return QCoreApplication::translate("Nebulens", "%1 张").arg(paths.size());
        }
        return QCoreApplication::translate("Nebulens", "未设置");
    };
    m_projectPanel->setCalibrationSummary(
        calibrationSummary(m_paramsPanel->darkFramePaths(),
                           m_paramsPanel->masterDarkPath()),
        calibrationSummary(m_paramsPanel->flatFramePaths(),
                           m_paramsPanel->masterFlatPath()),
        calibrationSummary(m_paramsPanel->biasFramePaths(),
                           m_paramsPanel->masterBiasPath()),
        calibrationSummary(m_paramsPanel->darkFlatFramePaths(),
                           m_paramsPanel->masterDarkFlatPath()),
        m_paramsPanel->deepSkyCalibrationInputsComplete());
    const bool hasSources = count >= required && !excludedSelection;
    m_readyToProcess = hasSources && calibrationReady;
    m_workflowRail->setStageComplete(
        WorkflowStage::Assets, hasSources);
    m_workflowRail->setStageComplete(
        WorkflowStage::Calibration,
        count >= required && calibrationReady);
    m_workflowRail->setStageWarning(
        WorkflowStage::Assets, excludedSelection || (count > 0 && count < required));
    m_workflowRail->setStageWarning(
        WorkflowStage::Calibration, count >= required && !calibrationReady);
    QString summary;
    if (excludedSelection)
        summary = QCoreApplication::translate("Nebulens", "已排除 · 按空格恢复");
    else if (count == 0)
        summary = QCoreApplication::translate("Nebulens", "拖入 RAW 开始");
    else if (m_scene == ProcessingScene::SingleFrame)
        summary = QFileInfo(m_projectPanel->currentFilePath()).fileName();
    else if (count == 1 && m_scene == ProcessingScene::Nightscape)
        summary = QCoreApplication::translate("Nebulens", "再加 1 张，或切换到单张精修");
    else if (count < required)
        summary = QCoreApplication::translate("Nebulens", "还需 %1 张照片").arg(required - count);
    else if (!calibrationReady)
        summary = QCoreApplication::translate("Nebulens", "请补齐校准素材");
    else
        summary = QCoreApplication::translate("Nebulens", "已选 %1 / %2 张").arg(count).arg(m_projectPanel->totalFileCount());
    m_toolbar->setProjectSummary(summary);
    m_paramsPanel->updateRefFrameList(included);
    m_paramsPanel->setSelectedReferenceFrame(m_projectPanel->referenceFramePath());
    m_paramsPanel->setAssetSummary(
        m_projectPanel->totalFileCount(), count,
        QFileInfo(m_projectPanel->referenceFramePath()).fileName(),
        hasSources);

    if (hasSources && scenePolicy(m_scene).groundMask)
        m_paramsPanel->recommendStackMethod(count);
    if (m_cachedStackedData || processingActive()) refreshInputRevision();
    refreshTaskActions();
    m_paramsPanel->setAdjustmentPreviewAvailable(quickPreviewEligible());
    if (processingActive()) return;
    if (excludedSelection) {
        setWorkflowStage(0, QCoreApplication::translate("Nebulens", "当前照片已排除，按空格恢复或选择其他照片"));
    } else if (m_readyToProcess) {
        QString status = QCoreApplication::translate("Nebulens", "%1 张照片已就绪").arg(count);
        if (m_scene == ProcessingScene::DeepSky && count < 6) {
            status += QCoreApplication::translate("Nebulens", " · 建议 6 张以上获得更稳健结果");
        }
        setWorkflowStage(
            m_scene == ProcessingScene::DeepSky ? 0 : 1,
            m_scene == ProcessingScene::DeepSky
                ? QCoreApplication::translate("Nebulens", "%1 张 Light 与校准帧已齐，可以开始处理")
                      .arg(count)
                : status);
    } else if (count < required) {
        const int remaining = required - count;
        setWorkflowStage(0,
            QCoreApplication::translate("Nebulens", "还需要 %1 张照片").arg(remaining));
    } else {
        setWorkflowStage(0, QCoreApplication::translate("Nebulens",
            "请补齐 Dark、Flat，以及 Bias 或同曝光 Dark Flat；也可导入 Master"));
    }
}

void MainWindow::setupMenuBar() {
    // 文件菜单
    auto* fileMenu = menuBar()->addMenu(
        QCoreApplication::translate("Nebulens", "文件"));

    auto* importAction = new QAction(
        QCoreApplication::translate("Nebulens", "导入 RAW..."), this);
    importAction->setShortcut(QKeySequence::Open);
    connect(importAction, &QAction::triggered, this, &MainWindow::onImportClicked);
    fileMenu->addAction(importAction);

    auto* importFolderAction = new QAction(
        QCoreApplication::translate("Nebulens", "导入文件夹..."), this);
    importFolderAction->setShortcut(QKeySequence("Ctrl+Shift+O"));
    connect(importFolderAction, &QAction::triggered, this, &MainWindow::onImportFolderClicked);
    fileMenu->addAction(importFolderAction);

    fileMenu->addSeparator();

    m_clearAction = new QAction(
        QCoreApplication::translate("Nebulens", "清空项目"), this);
    connect(m_clearAction, &QAction::triggered, this, &MainWindow::resetProject);
    fileMenu->addAction(m_clearAction);

    fileMenu->addSeparator();
    auto* preferences = fileMenu->addAction(QCoreApplication::translate("Nebulens", "设置"));
    preferences->setMenuRole(QAction::PreferencesRole);
    connect(preferences, &QAction::triggered, this, &MainWindow::onSettingsClicked);

    auto* exitAction = new QAction(
        QCoreApplication::translate("Nebulens", "退出"), this);
    exitAction->setShortcut(QKeySequence::Quit);
    connect(exitAction, &QAction::triggered, this, &QWidget::close);
    fileMenu->addAction(exitAction);

    // 编辑菜单
    auto* editMenu = menuBar()->addMenu(
        QCoreApplication::translate("Nebulens", "编辑"));

    m_removeAction = new QAction(
        QCoreApplication::translate("Nebulens", "移除所选"), this);
    m_removeAction->setShortcut(QKeySequence::Delete);
    connect(m_removeAction, &QAction::triggered, this, [this]() {
        if (!processingActive()) m_projectPanel->removeSelected();
    });
    editMenu->addAction(m_removeAction);

    // 视图菜单
    auto* viewMenu = menuBar()->addMenu(
        QCoreApplication::translate("Nebulens", "视图"));

    auto* cycleCompareAction = new QAction(
        QCoreApplication::translate("Nebulens", "循环对比"), this);
    cycleCompareAction->setShortcut(QKeySequence(QStringLiteral("B")));
    connect(cycleCompareAction, &QAction::triggered,
            m_previewPanel, &PreviewPanel::cycleComparisonMode);
    viewMenu->addAction(cycleCompareAction);

    m_beforeAfterAction = new QAction(
        QCoreApplication::translate("Nebulens", "处理前后分屏"), this);
    m_beforeAfterAction->setShortcut(
        QKeySequence(QStringLiteral("Shift+B")));
    m_beforeAfterAction->setCheckable(true);
    m_beforeAfterAction->setEnabled(false);
    connect(m_beforeAfterAction, &QAction::toggled,
            m_previewPanel, &PreviewPanel::setBeforeAfterMode);
    viewMenu->addAction(m_beforeAfterAction);

    viewMenu->addSeparator();

    auto* fitViewAction = new QAction(
        QCoreApplication::translate("Nebulens", "适应视图"), this);
    fitViewAction->setShortcut(QKeySequence(QStringLiteral("F")));
    connect(fitViewAction, &QAction::triggered, m_previewPanel, &PreviewPanel::fitToView);
    viewMenu->addAction(fitViewAction);

    auto* actualPixelsAction = new QAction(
        QCoreApplication::translate("Nebulens", "实际像素 (1:1)"), this);
    actualPixelsAction->setShortcut(QKeySequence(QStringLiteral("1")));
    connect(actualPixelsAction, &QAction::triggered, m_previewPanel, &PreviewPanel::resetZoom);
    viewMenu->addAction(actualPixelsAction);

    auto* maskAction = new QAction(
        QCoreApplication::translate("Nebulens", "蒙版叠加"), this);
    maskAction->setShortcut(QKeySequence(QStringLiteral("M")));
    connect(maskAction, &QAction::triggered,
            m_previewPanel, &PreviewPanel::toggleMaskOverlay);
    viewMenu->addAction(maskAction);
    auto* resultAction = new QAction(
        QCoreApplication::translate("Nebulens", "返回当前结果"), this);
    resultAction->setShortcut(QKeySequence(QStringLiteral("R")));
    connect(resultAction, &QAction::triggered,
            this, &MainWindow::showBestAvailableResult);
    viewMenu->addAction(resultAction);

    // 处理菜单
    auto* processMenu = menuBar()->addMenu(
        QCoreApplication::translate("Nebulens", "处理"));

    m_startAction = new QAction(
        QCoreApplication::translate("Nebulens", "处理并保存"), this);
    m_startAction->setShortcut(QKeySequence("Ctrl+Return"));
    connect(m_startAction, &QAction::triggered, this, &MainWindow::onProcessClicked);
    processMenu->addAction(m_startAction);

    m_exportAction = new QAction(
        QCoreApplication::translate("Nebulens", "另存一份"), this);
    m_exportAction->setShortcut(QKeySequence("Ctrl+E"));
    connect(m_exportAction, &QAction::triggered, this, &MainWindow::onExportClicked);
    processMenu->addAction(m_exportAction);

    // 帮助菜单
    auto* helpMenu = menuBar()->addMenu(
        QCoreApplication::translate("Nebulens", "帮助"));

    auto* updateAction = new QAction(
        QCoreApplication::translate("Nebulens", "检查更新..."), this);
    connect(updateAction, &QAction::triggered, this, [this]() {
        m_updateManager->checkForUpdates(true);
    });
    helpMenu->addAction(updateAction);
    auto* shortcutsAction = new QAction(QCoreApplication::translate("Nebulens", "快捷键..."), this);
    connect(shortcutsAction, &QAction::triggered,
            this, &MainWindow::showShortcutsDialog);
    helpMenu->addAction(shortcutsAction);
    helpMenu->addSeparator();

    auto* aboutAction = new QAction(
        QCoreApplication::translate("Nebulens", "关于"), this);
    connect(aboutAction, &QAction::triggered, this, &MainWindow::onAboutClicked);
    helpMenu->addAction(aboutAction);
}

void MainWindow::setupStatusBar() {
    m_taskStatusBar = new TaskStatusBar(this);
    setStatusBar(m_taskStatusBar);
    m_undoRemoveBtn = new QPushButton(statusBar());
    m_undoRemoveBtn->setProperty(
        StyleTokens::Properties::kVariant,
        StyleTokens::Properties::kGhost);
    m_undoRemoveBtn->setAccessibleName(QCoreApplication::translate("Nebulens", "撤销移除素材"));
    m_undoRemoveBtn->hide();
    statusBar()->addWidget(m_undoRemoveBtn);
    connect(m_undoRemoveBtn, &QPushButton::clicked, this, [this]() {
        m_projectPanel->undoLastRemoval();
    });
    m_pixelInfoLabel = new QLabel(QCoreApplication::translate("Nebulens", "RGB —"), statusBar());
    m_pixelInfoLabel->setProperty(
        StyleTokens::Properties::kTextRole,
        QString::fromLatin1(StyleTokens::Properties::kMono));
    m_pixelInfoLabel->setMinimumWidth(190);
    m_pixelInfoLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    statusBar()->addPermanentWidget(m_pixelInfoLabel);

    m_inlineProgress = m_taskStatusBar->progressBar();
}

void MainWindow::setWorkflowStage(int stage, const QString& status, bool complete) {
    if ((m_worker || complete) && stage >= 1) {
        m_workflowRail->setStageComplete(
            WorkflowStage::Calibration, true);
    }
    if ((m_worker || complete) && stage >= 2) {
        m_workflowRail->setStageComplete(
            WorkflowStage::Alignment, true);
    }
    if ((m_worker || complete) && stage >= 3) {
        m_workflowRail->setStageComplete(
            WorkflowStage::Stacking, true);
    }
    if (complete) {
        m_workflowRail->setStageComplete(
            WorkflowStage::Adjustment, true);
        m_workflowRail->setStageComplete(
            WorkflowStage::Output, true);
    }
    statusBar()->showMessage(status, complete ? 5000 : 0);
}

void MainWindow::setupConnections() {
    m_quickPreviewTimer = new QTimer(this);
    m_quickPreviewTimer->setSingleShot(true);
    m_quickPreviewTimer->setInterval(StyleTokens::Motion::kPreviewDebounceMs);
    connect(m_quickPreviewTimer, &QTimer::timeout,
            this, &MainWindow::startQuickPreview);

    // Toolbar 信号
    connect(m_toolbar, &Toolbar::importFilesClicked, this, &MainWindow::onImportClicked);
    connect(m_toolbar, &Toolbar::importFolderClicked, this, &MainWindow::onImportFolderClicked);
    connect(m_toolbar, &Toolbar::clearProjectClicked, this, &MainWindow::resetProject);
    connect(m_toolbar, &Toolbar::startProcessClicked, this, &MainWindow::onProcessClicked);
    connect(m_toolbar, &Toolbar::exportResultClicked, this, &MainWindow::onExportClicked);
    connect(m_toolbar, &Toolbar::settingsClicked, this, [this]() {
        onSettingsClicked();
    });
    connect(m_toolbar, &Toolbar::checkUpdatesClicked, this, [this]() {
        m_updateManager->checkForUpdates(true);
    });
    connect(m_toolbar, &Toolbar::shortcutsClicked,
            this, &MainWindow::showShortcutsDialog);
    connect(m_toolbar, &Toolbar::aboutClicked, this, &MainWindow::onAboutClicked);
    connect(m_toolbar, &Toolbar::sceneChanged,
            this, [this](ProcessingScene scene) { activateScene(scene); });
    connect(m_workflowRail, &WorkflowRail::stageChanged,
            m_paramsPanel, &ParamsPanel::showWorkflowStage);
    connect(m_projectPanel, &ProjectPanel::calibrationSettingsRequested,
            m_paramsPanel, &ParamsPanel::showCalibrationSettings);
    connect(m_projectPanel, &ProjectPanel::undoAvailabilityChanged,
            this, [this](bool available, const QString& fileName) {
                if (!m_undoRemoveBtn) return;
                m_undoRemoveBtn->setText(
                    available
                        ? QCoreApplication::translate("Nebulens", "撤销移除 · %1").arg(fileName)
                        : QString());
                m_undoRemoveBtn->setVisible(available);
            });
    connect(m_paramsPanel, &ParamsPanel::recentResultRequested,
            this, &MainWindow::loadRecentResultPreview);
    connect(m_paramsPanel, &ParamsPanel::revealResultRequested,
            this, [](const QString& path) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(
                    QFileInfo(path).isDir() ? path : QFileInfo(path).absolutePath()));
            });

    // 文件选择 -> 预览加载
    connect(m_projectPanel, &ProjectPanel::fileSelected, this, [this](const QString& filePath) {
        if (m_resettingProject) return;
        cancelPendingCanvasLoads();
        cancelQuickPreview(false);
        m_paramsPanel->setSelectedPhoto(filePath);
        m_previewPanel->loadImage(filePath);
        refreshTaskActions();
        m_previewPanel->setResultAvailable(
            !m_lastValidResultPreview.isNull(),
            false);
        if (m_scene == ProcessingScene::SingleFrame) {
            handleProcessingParametersChanged();
        } else {
            refreshExportAction();
        }
        statusBar()->showMessage(
            QCoreApplication::translate("Nebulens", "正在加载：%1").arg(QFileInfo(filePath).fileName()));
    });
    connect(m_previewPanel, &PreviewPanel::sourcePreviewReady, this,
            [this](const QString& filePath, const QImage& image,
                   int iso, double exposureTime, double aperture,
                   int focalLength) {
                m_projectPanel->applyPreviewData(
                    filePath, image, iso, exposureTime, aperture,
                    focalLength);
                if (m_projectPanel->currentFilePath() == filePath) {
                    m_paramsPanel->setSelectedPhoto(filePath, iso, exposureTime, aperture, focalLength);
                    syncMaskOverlay();
                    m_pixelInfoLabel->setText(QCoreApplication::translate("Nebulens", "RGB —"));
                    statusBar()->showMessage(
                        QCoreApplication::translate("Nebulens", "已加载：%1")
                            .arg(QFileInfo(filePath).fileName()),
                        3000);
                }
            });
    connect(m_previewPanel, &PreviewPanel::mousePixelInfo,
            this, [this](int x, int y, int r, int g, int b) {
                m_pixelInfoLabel->setText(
                    QCoreApplication::translate("Nebulens", "%1,%2 · RGB %3,%4,%5")
                        .arg(x).arg(y).arg(r).arg(g).arg(b));
            });
    connect(m_previewPanel, &PreviewPanel::sourcePreviewFailed, this,
            [this](const QString& filePath) {
                m_projectPanel->requestThumbnail(filePath);
                if (m_projectPanel->currentFilePath() == filePath) {
                    statusBar()->showMessage(
                        QCoreApplication::translate("Nebulens", "预览加载失败：%1")
                            .arg(QFileInfo(filePath).fileName()),
                        5000);
                }
            });

    // 元数据请求
    connect(m_projectPanel, &ProjectPanel::requestMetadata, this, [this](const QString& filePath) {
        onViewMetadata(filePath);
    });

    // 预览区空状态导入按钮
    connect(m_previewPanel, &PreviewPanel::importRequested, this, &MainWindow::onImportClicked);
    connect(m_previewPanel, &PreviewPanel::resultRequested, this, [this]() {
        statusBar()->clearMessage();
        showBestAvailableResult();
    });
    connect(m_paramsPanel, &ParamsPanel::modifiedCameraGrayPointRequested,
            this, [this]() {
                if (!quickPreviewEligible()) {
                    m_paramsPanel->clearModifiedCameraGrayPoint();
                    QMessageBox::information(
                        this, QCoreApplication::translate("Nebulens", "手动灰点"),
                        QCoreApplication::translate("Nebulens",
                            "请先完成一次正式处理。之后可在结果预览中采样，"
                            "并立即通过快速预览检查色彩。"));
                    return;
                }
                cancelQuickPreview(false);
                showBestAvailableResult();
                m_previewPanel->setPointSelectionActive(true);
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens", "请在结果中点击应为灰色的天空区域"));
            });
    connect(m_previewPanel, &PreviewPanel::imagePointSelected,
            this, [this](double normalizedX, double normalizedY) {
                if (processingActive() || !m_previewPanel->isShowingResult() || !quickPreviewEligible()) return;
                m_views[m_scene].graySampleKey = currentUpstreamSignature();
                m_paramsPanel->setModifiedCameraGrayPoint(
                    normalizedX, normalizedY);
                m_previewPanel->setSelectedPoint(
                    normalizedX, normalizedY);
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens", "灰点已采样，正在更新快速预览"), 3000);
            });

    // 项目面板拖放导入
    connect(m_projectPanel, &ProjectPanel::filesDropped, this, [this](const QStringList& paths) {
        if (!paths.isEmpty()) {
            statusBar()->showMessage(
                QCoreApplication::translate("Nebulens", "拖放导入 %1 个文件").arg(paths.size()),
                5000
            );
        } else {
            onImportClicked();
        }
    });

    // 文件变化 -> 更新按钮状态 & 参考帧列表 & 智能推荐堆栈算法
    connect(m_projectPanel, &ProjectPanel::filesChanged, this, [this]() {
        if (m_resettingProject) return;
        if (m_maskPreviewWorker) cancelPendingCanvasLoads();
        const auto sources = m_projectPanel->includedFilePaths();
        for (auto& pair : m_views) {
            if (pair.second.mask.sources != sources) pair.second.mask = {};
            pair.second.graySampleKey.clear();
        }
        if (m_mask.sources != sources) {
            m_mask = {};
            m_previewPanel->clearMaskOverlay();
            m_maskOverlaySourceFile.clear();
        }
        m_paramsPanel->invalidateSceneSamples();
        markCachedResultStale(
            QCoreApplication::translate("Nebulens", "素材已修改 · 这是上次处理的成片"));
        m_workflowRail->setStageComplete(WorkflowStage::Alignment, false);
        m_workflowRail->setStageComplete(WorkflowStage::Stacking, false);
        m_workflowRail->setStageComplete(WorkflowStage::Adjustment, false);
        m_workflowRail->setStageComplete(WorkflowStage::Output, false);
        updateProjectReadiness();
    });

    connect(m_paramsPanel, &ParamsPanel::referenceChoiceChanged, this,
            [this](const QString& path) {
                if (!m_resettingProject && !processingActive()) m_projectPanel->setReferenceFrame(path);
                m_paramsPanel->setSelectedReferenceFrame(m_projectPanel->referenceFramePath());
            });
    connect(m_projectPanel, &ProjectPanel::referenceFrameChanged, this, [this]() {
        if (m_resettingProject) return;
        m_paramsPanel->invalidateSceneSamples();
        const QString projectReference =
            m_projectPanel->referenceFramePath();
        for (auto& pair : m_views) {
            if (!projectReference.isEmpty() && pair.second.mask.reference != projectReference)
                pair.second.mask = {};
            pair.second.graySampleKey.clear();
        }
        const bool referenceLeavesEditedMask =
            !m_mask.pixels.empty() &&
            !projectReference.isEmpty() &&
            projectReference != m_mask.reference;
        // Both controls reflect the reference owned by the project.
        m_paramsPanel->setSelectedReferenceFrame(projectReference);
        const bool discarded = discardEditedMaskForDifferentReference() || referenceLeavesEditedMask;
        statusBar()->showMessage(
            discarded
                ? QCoreApplication::translate("Nebulens",
                      "参考帧已更新，请为新参考帧重新检测和修补地景")
                : QCoreApplication::translate("Nebulens", "参考帧已更新"),
            discarded ? 5000 : 2000);
        handleProcessingParametersChanged();
    });

    connect(m_previewPanel, &PreviewPanel::comparisonAvailabilityChanged,
            this, [this](bool available) {
                if (!m_beforeAfterAction) return;
                m_beforeAfterAction->setEnabled(available);
                if (!available) m_beforeAfterAction->setChecked(false);
            });
    connect(m_previewPanel, &PreviewPanel::beforeAfterModeChanged,
            this, [this](bool enabled) {
                if (!m_beforeAfterAction) return;
                const QSignalBlocker blocker(m_beforeAfterAction);
                m_beforeAfterAction->setChecked(enabled);
            });
    connect(m_previewPanel, &PreviewPanel::editedMaskChanged,
            this, [this]() {
                if (m_resettingProject || !automaticMaskEnabled() ||
                    !m_previewPanel->isShowingSource(m_maskOverlaySourceFile)) return;
                if (m_previewPanel->hasEditedMask()) {
                    m_mask.pixels = m_previewPanel->editedMask();
                    m_mask.width =
                        m_previewPanel->editedMaskWidth();
                    m_mask.height =
                        m_previewPanel->editedMaskHeight();
                    m_mask.sources =
                        m_projectPanel->filePaths();
                    m_mask.reference = m_maskOverlaySourceFile;
                    if (!m_mask.reference.isEmpty()) {
                        if (m_projectPanel->referenceFramePath() !=
                            m_mask.reference) {
                            m_projectPanel->setReferenceFrame(
                                m_mask.reference);
                        }
                        statusBar()->showMessage(
                            QCoreApplication::translate("Nebulens",
                                "地景蒙版已绑定参考帧：%1")
                                .arg(QFileInfo(m_mask.reference)
                                         .fileName()),
                            4000);
                    }
                } else {
                    m_mask.pixels.clear();
                    m_mask.width = 0;
                    m_mask.height = 0;
                    m_mask.sources.clear();
                    m_mask.reference.clear();
                }
                m_mask.revision = ++m_maskVersion;
                handleProcessingParametersChanged();
            });
    connect(m_previewPanel, &PreviewPanel::maskRefinementStarted,
            this, [this]() {
                refreshTaskActions();
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens", "正在根据笔迹贴合地景边缘..."));
            });
    connect(m_previewPanel, &PreviewPanel::maskRefinementFinished,
            this, [this](bool success) {
                refreshTaskActions();
                statusBar()->showMessage(
                    success
                        ? QCoreApplication::translate("Nebulens", "蒙版已贴合边缘，可继续修补或开始处理")
                        : QCoreApplication::translate("Nebulens", "蒙版精修失败，已保留上一次结果"),
                    4000);
            });

    // 参数变化
    connect(m_paramsPanel, &ParamsPanel::paramsChanged, this, [this]() {
        if (m_switchingScene || m_resettingProject) return;
        discardEditedMaskForDifferentReference();
        syncMaskOverlay();
        handleProcessingParametersChanged();
    });

    // 天地分离蒙版预览请求 -> 使用 MaskPreviewWorker
    connect(m_paramsPanel, &ParamsPanel::maskPreviewRequested, this, [this]() {
        if (m_maskPreviewWorker || processingActive()) return;
        const QString currentFile = m_projectPanel->currentFilePath();
        if (currentFile.isEmpty()) {
            QMessageBox::information(
                this, QCoreApplication::translate("Nebulens", "提示"),
                QCoreApplication::translate(
                    "Nebulens", "请先选择一张图像用于检测"));
            return;
        }

        if (!m_projectPanel->includedFilePaths().contains(currentFile)) {
            statusBar()->showMessage(QCoreApplication::translate("Nebulens", "当前照片已排除，按空格恢复或选择其他照片"));
            return;
        }
        // A detected mask belongs to the RAW, never to a cropped result or a
        // history preview. A later navigation invalidates both pending loads.
        cancelPendingCanvasLoads();
        cancelQuickPreview(false);
        if (!m_previewPanel->isShowingSource(currentFile)) {
            m_previewPanel->loadImage(currentFile);
            m_previewPanel->setResultAvailable(!m_lastValidResultPreview.isNull(), false);
            refreshExportAction();
        }
        m_paramsPanel->setDetectMaskEnabled(false);
        const uint64_t generation = m_canvasGeneration;
        int feather = m_paramsPanel->featherRadius();
        const QString maskSourceFile = currentFile;
        MaskPreviewWorker* worker = new MaskPreviewWorker(currentFile, feather, this);
        m_maskPreviewWorker = worker;
        refreshTaskActions();
        connect(worker, &MaskPreviewWorker::finished, this,
                [this, worker, maskSourceFile, generation]() {
            worker->deleteLater();
            m_maskPreviewWorker = nullptr;
            m_paramsPanel->setDetectMaskEnabled(true);
            refreshTaskActions();
            if (generation != m_canvasGeneration ||
                !m_paramsPanel->skyGroundSeparationEnabled() ||
                !m_projectPanel->includedFilePaths().contains(maskSourceFile) ||
                m_paramsPanel->skyGroundMode() != SkyGroundMask::AutoDetect ||
                m_projectPanel->currentFilePath() != maskSourceFile) return;
            if (!worker->errorString().isEmpty()) {
                QMessageBox::warning(this, QCoreApplication::translate("Nebulens", "错误"),
                                     worker->errorString());
                return;
            }
            m_maskOverlaySourceFile = maskSourceFile;
            m_previewPanel->setMaskOverlay(worker->takeMask(), worker->width(), worker->height());
            statusBar()->showMessage(QCoreApplication::translate(
                "Nebulens", "地景检测完成 · 青灰为天空，琥珀为地景"), 5000);
        });
        worker->start();
    });
}

QString MainWindow::formatExposureTime(double seconds) {
    if (seconds >= 1.0) {
        return QString("%1s").arg(seconds, 0, 'f', seconds >= 10.0 ? 0 : 1);
    }
    if (seconds > 0.0) {
        return QString("1/%1s").arg(qRound(1.0 / seconds));
    }
    return QCoreApplication::translate("Nebulens", "—");
}

bool MainWindow::processingActive() const {
    // A stopped thread can still have its completion queued on the UI thread.
    return m_worker || m_exportWorker;
}

void MainWindow::refreshTaskActions() {
    const bool busy = processingActive();
    const bool ready = m_readyToProcess && !m_maskPreviewWorker &&
                       !m_previewPanel->maskRefinementActive();
    m_toolbar->enableProcess(ready);
    m_startAction->setEnabled(busy || ready);
    m_clearAction->setEnabled(!busy);
    m_removeAction->setEnabled(!busy);
    refreshExportAction();
}

void MainWindow::refreshExportAction() {
    m_previewPanel->setSamplingAvailable(!processingActive() && quickPreviewEligible());
    const bool current = m_scene != ProcessingScene::Timelapse &&
        !m_resettingProject && !processingActive() &&
        m_cachedStackedData && !m_lastProcessedSignature.isEmpty() &&
        !m_previewPanel->isShowingHistoryResult() &&
        currentProcessingSignature() == m_lastProcessedSignature;
    m_toolbar->enableExport(current);
    m_exportAction->setEnabled(current);
}

void MainWindow::unlockTask() {
    m_toolbar->setProcessing(false);
    m_projectPanel->setEditingEnabled(true);
    m_paramsPanel->setEnabled(true);
    m_paramsPanel->setAdjustmentPreviewAvailable(quickPreviewEligible());
    m_inlineProgress->setRange(0, 100);
    m_taskStatusBar->setProgressVisible(false);
    refreshTaskActions();
}

void MainWindow::resetProject() {
    if (processingActive()) return;
    m_resettingProject = true;
    ++m_projectGeneration;
    m_views.clear();
    m_reports.clear();
    m_inputRevision.clear();
    m_inputPaths.clear();
    cancelPendingCanvasLoads();
    invalidateCachedResult();
    m_lastValidResultPreview = {};
    m_lastValidResultPreviewKey.clear();
    m_resultWasVisibleBeforeRun = false;
    m_mask = {};
    m_maskOverlaySourceFile.clear();
    m_projectPanel->clearFiles();
    m_previewPanel->clearMaskOverlay();
    m_previewPanel->clearImage();
    m_paramsPanel->clearProjectSources();
    for (const auto stage : {WorkflowStage::Alignment, WorkflowStage::Stacking,
                            WorkflowStage::Adjustment, WorkflowStage::Output}) {
        m_workflowRail->setStageComplete(stage, false);
        m_workflowRail->setStageWarning(stage, false);
    }
    m_resettingProject = false;
    updateProjectReadiness();
    statusBar()->showMessage(QCoreApplication::translate("Nebulens", "项目已清空"), 3000);
}

void MainWindow::finishStaleDelivery(const QString& savedPath) {
    const bool wasViewingResult = m_previewPanel->isShowingResult();
    invalidateCachedResult();
    if (wasViewingResult) {
        const QString source = m_projectPanel->currentFilePath();
        m_previewPanel->clearImage();
        if (!source.isEmpty()) m_previewPanel->loadImage(source);
    }
    m_previewPanel->setResultAvailable(!m_lastValidResultPreview.isNull());
    for (const auto stage : {WorkflowStage::Alignment, WorkflowStage::Stacking,
                            WorkflowStage::Adjustment, WorkflowStage::Output}) {
        m_workflowRail->setStageComplete(stage, false);
    }
    QString message = QCoreApplication::translate("Nebulens", "结果需要更新");
    if (!savedPath.isEmpty()) {
        m_paramsPanel->refreshRecentResults();
        message += QStringLiteral(" | ") +
            QCoreApplication::translate("Nebulens", "已导出到：%1").arg(savedPath);
    }
    publishReport({QCoreApplication::translate("Nebulens", "素材已变化 · 结果仅供查看"), message, savedPath});
    statusBar()->showMessage(message, 5000);
}

QString MainWindow::effectiveReferenceFrame() const {
    const QStringList files = m_projectPanel->includedFilePaths();
    const QString reference = m_projectPanel->referenceFramePath();
    return files.contains(reference) ? reference : QString();
}

QString MainWindow::effectiveSingleFrameSource() const {
    const QStringList files = m_projectPanel->includedFilePaths();
    if (files.isEmpty()) return QString();
    const QString source = m_projectPanel->currentFilePath();
    return files.contains(source) ? source : QString();
}

bool MainWindow::discardEditedMaskForDifferentReference() {
    if (m_mask.pixels.empty()) return false;
    const QString reference = effectiveReferenceFrame();
    if (reference.isEmpty() || reference == m_mask.reference) {
        return false;
    }
    m_mask = {};
    m_maskOverlaySourceFile.clear();
    m_previewPanel->clearMaskOverlay();
    return true;
}

bool MainWindow::automaticMaskEnabled() const {
    return m_paramsPanel->skyGroundSeparationEnabled() &&
        m_paramsPanel->skyGroundMode() == SkyGroundMask::AutoDetect;
}

bool MainWindow::useEditedMask() const {
    return automaticMaskEnabled() && !m_mask.pixels.empty() &&
        m_mask.sources == m_projectPanel->includedFilePaths();
}

void MainWindow::syncMaskOverlay() {
    if (!automaticMaskEnabled()) {
        if (m_maskPreviewWorker) cancelPendingCanvasLoads();
        if (!m_maskOverlaySourceFile.isEmpty()) {
            m_previewPanel->clearMaskOverlay();
            m_maskOverlaySourceFile.clear();
        }
    } else if (useEditedMask() && m_previewPanel->isShowingSource(m_mask.reference) &&
               !m_previewPanel->hasEditedMask()) {
        m_maskOverlaySourceFile = m_mask.reference;
        m_previewPanel->restoreEditedMask(m_mask.pixels, m_mask.width, m_mask.height);
    }
}

void MainWindow::validateGraySample() {
    if (!m_paramsPanel->hasModifiedCameraGrayPoint()) return;
    if (m_views[m_scene].graySampleKey == currentUpstreamSignature()) return;
    m_paramsPanel->clearModifiedCameraGrayPoint();
    m_previewPanel->clearSelectedPoint();
}

void MainWindow::refreshInputRevision(bool force) {
    // Walking a whole network volume on each slider update used to repeat
    // several times per event. Stat inputs at job and delivery boundaries.
    QStringList paths = m_scene == ProcessingScene::SingleFrame
        ? QStringList{effectiveSingleFrameSource()} : m_projectPanel->includedFilePaths();
    if (m_scene == ProcessingScene::DeepSky) {
        paths << m_paramsPanel->darkFramePaths() << m_paramsPanel->flatFramePaths()
              << m_paramsPanel->biasFramePaths() << m_paramsPanel->darkFlatFramePaths()
              << m_paramsPanel->masterDarkPath() << m_paramsPanel->masterFlatPath()
              << m_paramsPanel->masterBiasPath() << m_paramsPanel->masterDarkFlatPath();
    }
    if (m_paramsPanel->skyGroundSeparationEnabled() &&
        m_paramsPanel->skyGroundMode() == SkyGroundMask::UserMask)
        paths << m_paramsPanel->userMaskPath();
    paths.removeAll(QString());
    if (!force && paths == m_inputPaths) return;
    m_inputPaths = paths;
    QByteArray metadata;
    QDataStream stream(&metadata, QIODevice::WriteOnly);
    for (const QString& path : paths) {
        const QFileInfo info(path);
        stream << path << info.canonicalFilePath() << info.size()
               << info.lastModified().toMSecsSinceEpoch();
    }
    m_inputRevision = QString::fromLatin1(
        QCryptographicHash::hash(metadata, QCryptographicHash::Sha256).toHex());
}

QString MainWindow::currentUpstreamSignature() const {
    QString key = m_paramsPanel->upstreamSignature() + '|' + m_inputRevision;
    if (useEditedMask()) key += '|' + QString::number(m_mask.revision);
    return key;
}

QString MainWindow::currentProcessingSignature() const {
    return currentUpstreamSignature() + QStringLiteral("||") +
        m_paramsPanel->finishingSignature();
}

void MainWindow::handleProcessingParametersChanged() {
    if (m_resettingProject || m_switchingScene) return;
    updateProjectReadiness();
    if (m_paramsPanel->hasModifiedCameraGrayPoint()) {
        refreshInputRevision();
        validateGraySample();
    }
    if (!m_cachedStackedData || m_lastResultScene != m_scene || processingActive()) return;
    const bool current =
        currentProcessingSignature() == m_lastProcessedSignature;
    const bool upstreamCurrent =
        currentUpstreamSignature() == m_lastProcessedUpstreamSignature;
    if (!upstreamCurrent) {
        m_workflowRail->setStageComplete(WorkflowStage::Alignment, false);
        m_workflowRail->setStageComplete(WorkflowStage::Stacking, false);
        m_workflowRail->setStageComplete(WorkflowStage::Adjustment, false);
    } else if (!current) {
        m_workflowRail->setStageComplete(WorkflowStage::Adjustment, false);
    }
    m_workflowRail->setStageComplete(WorkflowStage::Output, current);
    refreshExportAction();
    if (current) {
        cancelQuickPreview(false);
        setWorkflowStage(3,
            QCoreApplication::translate("Nebulens", "当前结果 · %1 帧 · %2×%3")
                .arg(m_cachedFrameCount).arg(m_cachedWidth).arg(m_cachedHeight),
            true);
        if (m_previewPanel->isShowingResult()) {
            showBestAvailableResult();
        }
    } else if (quickPreviewEligible()) {
        if (m_previewPanel->isShowingResult()) {
            m_previewPanel->setResultLabel(QCoreApplication::translate("Nebulens", "参数已修改 · 这是上次处理的成片"));
        }
        if (currentQuickPreviewAvailable()) {
            if (m_previewPanel->isShowingResult()) showBestAvailableResult();
            setWorkflowStage(3, QCoreApplication::translate("Nebulens",
                "快速预览已更新 · 完整导出需重新处理"));
        } else {
            scheduleQuickPreview();
        }
    } else {
        cancelQuickPreview(false);
        if (m_previewPanel->isShowingResult()) {
            m_previewPanel->setResultLabel(QCoreApplication::translate("Nebulens", "参数已修改 · 这是上次处理的成片"));
        }
        setWorkflowStage(1,
            QCoreApplication::translate("Nebulens", "参数已修改，重新处理后生效"));
    }
}

bool MainWindow::quickPreviewEligible() const {
    return m_scene != ProcessingScene::Timelapse &&
        m_quickPreviewSource && !m_quickPreviewSource->empty() &&
        currentUpstreamSignature() ==
            m_lastProcessedUpstreamSignature;
}

bool MainWindow::currentQuickPreviewAvailable() const {
    return quickPreviewEligible() &&
        !m_cachedQuickPreviewResult.empty() &&
        m_quickPreviewSignature == m_paramsPanel->finishingSignature();
}

void MainWindow::showBestAvailableResult() {
    cancelPendingCanvasLoads();
    m_pixelInfoLabel->setText(QCoreApplication::translate("Nebulens", "RGB —"));
    // Preserve the observation point across finishing-only previews.
    if (m_previewPanel->isShowingHistoryResult()) statusBar()->clearMessage();
    const QString contentKey = QStringLiteral("result:%1:").arg(m_projectGeneration) +
                               m_lastProcessedUpstreamSignature;
    if (currentQuickPreviewAvailable()) {
        m_previewPanel->setFullResolutionSource({}, 0, 0);
        if (!m_cachedBeforePreview.isNull()) {
            m_previewPanel->loadRgb16BitComparison(
                m_cachedBeforePreview, m_cachedQuickPreviewResult,
                m_quickPreviewWidth, m_quickPreviewHeight,
                m_cachedBeforeBlackPoint, m_cachedBeforeWhitePoint,
                contentKey);
        } else {
            m_previewPanel->loadRgb16BitImage(
                m_cachedQuickPreviewResult,
                m_quickPreviewWidth, m_quickPreviewHeight,
                contentKey);
        }
        m_previewPanel->setResultLabel(QCoreApplication::translate("Nebulens",
            "快速预览 %1×%2 · 完整导出需重新处理")
            .arg(m_quickPreviewWidth).arg(m_quickPreviewHeight));
        if (m_paramsPanel->modifiedCameraColorEnabled() &&
            m_paramsPanel->modifiedCameraColorMode() ==
                ModifiedCameraNeutralMode::ManualPoint &&
            m_paramsPanel->hasModifiedCameraGrayPoint()) {
            m_previewPanel->setSelectedPoint(
                m_paramsPanel->modifiedCameraGrayPointX(),
                m_paramsPanel->modifiedCameraGrayPointY());
        } else {
            m_previewPanel->clearSelectedPoint();
        }
        m_previewPanel->setResultAvailable(true, true);
        refreshExportAction();
        return;
    }
    if (!m_cachedStackedData || m_lastResultScene != m_scene) {
        if (!m_lastValidResultPreview.isNull()) {
            m_previewPanel->loadReadOnlyResultPreview(
                m_lastValidResultPreview,
                m_lastValidResultPreviewKey,
                QCoreApplication::translate("Nebulens", "上次有效结果 · 只读"));
            m_previewPanel->setResultAvailable(true, true);
        }
        refreshExportAction();
        return;
    }
    m_previewPanel->setFullResolutionSource(m_cachedStackedData, m_cachedWidth, m_cachedHeight);
    if (!m_cachedBeforePreview.isNull()) {
        m_previewPanel->loadRgb16BitComparison(
            m_cachedBeforePreview, *m_cachedStackedData,
            m_cachedWidth, m_cachedHeight,
            m_cachedBeforeBlackPoint, m_cachedBeforeWhitePoint,
            contentKey);
    } else {
        m_previewPanel->loadRgb16BitImage(
            *m_cachedStackedData, m_cachedWidth, m_cachedHeight,
            contentKey);
    }
    if (currentProcessingSignature() == m_lastProcessedSignature) {
        m_previewPanel->setResultLabel(QString());
    } else {
        m_previewPanel->setResultLabel(
            QCoreApplication::translate("Nebulens", "参数已修改 · 这是上次处理的成片"));
    }
    if (m_paramsPanel->modifiedCameraColorEnabled() &&
        m_paramsPanel->modifiedCameraColorMode() ==
            ModifiedCameraNeutralMode::ManualPoint &&
        m_paramsPanel->hasModifiedCameraGrayPoint()) {
        m_previewPanel->setSelectedPoint(
            m_paramsPanel->modifiedCameraGrayPointX(),
            m_paramsPanel->modifiedCameraGrayPointY());
    } else {
        m_previewPanel->clearSelectedPoint();
    }
    m_previewPanel->setResultAvailable(true, true);
    refreshExportAction();
}

void MainWindow::cancelQuickPreview(bool waitForDone) {
    if (m_quickPreviewTimer) m_quickPreviewTimer->stop();
    m_quickPreviewPending = false;
    ++m_quickPreviewGeneration;
    if (m_quickPreviewWorker && m_quickPreviewWorker->isRunning()) {
        m_quickPreviewWorker->requestCancel();
        if (waitForDone) m_quickPreviewWorker->wait();
    }
}

void MainWindow::scheduleQuickPreview() {
    if (!quickPreviewEligible() || processingActive()) return;
    ++m_quickPreviewGeneration;
    if (m_quickPreviewWorker && m_quickPreviewWorker->isRunning()) {
        m_quickPreviewWorker->requestCancel();
    }
    if (m_quickPreviewTimer) m_quickPreviewTimer->start();
    setWorkflowStage(3, QCoreApplication::translate("Nebulens", "参数已修改 · 准备快速预览"));
}

void MainWindow::startQuickPreview() {
    if (!quickPreviewEligible() || processingActive()) return;
    if (m_quickPreviewWorker) {
        m_quickPreviewPending = true;
        m_quickPreviewWorker->requestCancel();
        return;
    }

    m_quickPreviewPending = false;
    const uint64_t generation = m_quickPreviewGeneration;
    const QString finishingSignature =
        m_paramsPanel->finishingSignature();
    auto* worker = new QuickPreviewWorker(
        m_quickPreviewSource,
        m_quickPreviewWidth, m_quickPreviewHeight,
        m_quickPreviewMask,
        JobConfiguration::finishing(m_scene, *m_paramsPanel), generation, this);
    m_quickPreviewWorker = worker;
    connect(worker, &QuickPreviewWorker::stageMessage, this,
            [this, generation](const QString& message) {
                if (generation != m_quickPreviewGeneration) return;
                setWorkflowStage(3, message);
            });
    connect(worker, &QuickPreviewWorker::finished, this,
            [this, worker, generation, finishingSignature]() {
                const bool isLatest =
                    !processingActive() && generation == m_quickPreviewGeneration &&
                    finishingSignature ==
                        m_paramsPanel->finishingSignature() &&
                    quickPreviewEligible();
                if (isLatest && !worker->wasCancelled() &&
                    worker->errorString().isEmpty()) {
                    std::vector<uint16_t> result = worker->takeResult();
                    if (!result.empty()) {
                        m_cachedQuickPreviewResult = std::move(result);
                        m_quickPreviewSignature = finishingSignature;
                        showBestAvailableResult();
                        setWorkflowStage(3, QCoreApplication::translate("Nebulens",
                            "快速预览已更新 · 完整导出需重新处理"));
                        const StarReductionStats& starStats =
                            worker->starReductionStats();
                        if (m_paramsPanel->starReduceEnabled()) {
                            statusBar()->showMessage(
                                QCoreApplication::translate("Nebulens",
                                    "快速预览已更新 · 缩星处理 %1 颗，"
                                    "请重新处理后检查原始像素")
                                    .arg(starStats.processedStars),
                                4000);
                        } else if (m_paramsPanel->starDefringeEnabled()) {
                            statusBar()->showMessage(
                                QCoreApplication::translate("Nebulens",
                                    "快速预览已更新 · 去紫边修正 %1 个星缘像素")
                                    .arg(worker->starDefringeStats()
                                             .defringedPixels),
                                4000);
                        } else {
                            statusBar()->showMessage(
                                QCoreApplication::translate("Nebulens", "快速预览已更新"), 2500);
                        }
                    }
                } else if (isLatest && !worker->wasCancelled()) {
                    statusBar()->showMessage(
                        QCoreApplication::translate("Nebulens", "快速预览失败：%1")
                            .arg(worker->errorString()),
                        4000);
                }
                if (m_quickPreviewWorker == worker) {
                    m_quickPreviewWorker = nullptr;
                }
                worker->deleteLater();
                if (m_quickPreviewPending && quickPreviewEligible()) {
                    m_quickPreviewPending = false;
                    m_quickPreviewTimer->start();
                }
            });
    worker->start();
}

void MainWindow::invalidateCachedResult() {
    cancelQuickPreview(false);
    m_previewPanel->setFullResolutionSource({}, 0, 0);
    m_cachedStackedData.reset();
    m_cachedBeforePreview = QImage();
    m_cachedBeforeBlackPoint = 0;
    m_cachedBeforeWhitePoint = 65535;
    m_cachedWidth = 0;
    m_cachedHeight = 0;
    m_cachedFrameCount = 0;
    m_quickPreviewSource.reset();
    m_quickPreviewMask.reset();
    m_cachedQuickPreviewResult.clear();
    m_cachedQuickPreviewResult.shrink_to_fit();
    m_quickPreviewWidth = 0;
    m_quickPreviewHeight = 0;
    m_quickPreviewSignature.clear();
    m_lastProcessedSignature.clear();
    m_lastProcessedUpstreamSignature.clear();
    refreshExportAction();
    if (m_previewPanel) {
        m_previewPanel->setResultAvailable(false);
        m_previewPanel->clearComparison();
    }
}

void MainWindow::markCachedResultStale(const QString& reason) {
    cancelQuickPreview(false);
    m_quickPreviewSource.reset();
    m_quickPreviewMask.reset();
    m_cachedQuickPreviewResult.clear();
    m_cachedQuickPreviewResult.shrink_to_fit();
    m_quickPreviewWidth = 0;
    m_quickPreviewHeight = 0;
    m_quickPreviewSignature.clear();
    refreshExportAction();
    if (!m_previewPanel || m_lastValidResultPreview.isNull()) return;
    const bool viewingResult = m_previewPanel->isShowingResult();
    m_previewPanel->setResultAvailable(true, viewingResult);
    if (viewingResult) m_previewPanel->setResultLabel(reason);
}

void MainWindow::restoreLastValidResultAfterFailedRun() {
    if (m_lastValidResultPreview.isNull()) return;
    if (m_resultWasVisibleBeforeRun) {
        m_previewPanel->loadReadOnlyResultPreview(
            m_lastValidResultPreview,
            m_lastValidResultPreviewKey,
            QCoreApplication::translate("Nebulens", "上次有效结果 · 本次处理未完成"));
        m_previewPanel->setResultAvailable(true, true);
    } else {
        m_previewPanel->setResultAvailable(true, false);
    }
    refreshExportAction();
}

void MainWindow::onImportClicked() {
    if (processingActive()) {
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "处理完成后再添加照片"), 3000);
        return;
    }
    QStringList fileNames = FileDialogUtils::getOpenFileNames(
        this,
        QCoreApplication::translate("Nebulens", "选择 RAW 文件"),
        QString(),
        QCoreApplication::translate(
            "Nebulens",
            "RAW 文件 (*.nef *.cr2 *.arw *.dng *.raw *.orf *.raf *.pef *.cr3);;所有文件 (*)"));

    if (!fileNames.isEmpty()) {
        importFiles(fileNames);
        statusBar()->showMessage(
            QCoreApplication::translate("Nebulens", "已导入 %1 个文件").arg(fileNames.size()),
            5000
        );
    }
}

void MainWindow::onImportFolderClicked() {
    if (processingActive()) {
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "处理完成后再添加文件夹"), 3000);
        return;
    }
    QString dir = FileDialogUtils::getExistingDirectory(
        this,
        QCoreApplication::translate(
            "Nebulens", "选择包含 RAW 文件的文件夹"),
        QString());
    if (!dir.isEmpty()) {
        QDir directory(dir);
        QStringList filters;
        filters << "*.nef" << "*.cr2" << "*.arw" << "*.dng" << "*.raw" << "*.orf" << "*.raf" << "*.pef" << "*.cr3";
        filters << "*.NEF" << "*.CR2" << "*.ARW" << "*.DNG" << "*.RAW" << "*.ORF" << "*.RAF" << "*.PEF" << "*.CR3";
        directory.setNameFilters(filters);
        QStringList files = directory.entryList(QDir::Files);
        QStringList fullPaths;
        for (const QString& f : files) {
            fullPaths.append(directory.absoluteFilePath(f));
        }
        if (!fullPaths.isEmpty()) {
            if (!m_sceneActive) activateScene(ProcessingScene::Nightscape);
            m_projectPanel->addFiles(fullPaths);
            statusBar()->showMessage(
                QCoreApplication::translate("Nebulens", "从文件夹导入 %1 个文件").arg(fullPaths.size()),
                5000
            );
        }
    }
}

void MainWindow::onViewMetadata(const QString& filePath) {
    RawImageLoader loader;
    RawImageLoader::Metadata metadata;
    if (!loader.loadMetadata(filePath, metadata)) {
        QMessageBox::warning(
            this, QCoreApplication::translate("Nebulens", "元数据"),
            QCoreApplication::translate("Nebulens", "无法加载文件元数据"));
        return;
    }
    QString info = QCoreApplication::translate("Nebulens", "<b>文件路径：</b>%1<br>"
        "<b>相机型号：</b>%2<br>"
        "<b>ISO：</b>%3<br>"
        "<b>曝光时间：</b>%4<br>"
        "<b>光圈：</b>%5<br>"
        "<b>焦距：</b>%6 mm<br>"
        "<b>尺寸：</b>%7×%8<br>"
        "<b>时间戳：</b>%9"
    ).arg(filePath)
     .arg(QString::fromStdString(metadata.cameraModel))
     .arg(metadata.iso)
     .arg(formatExposureTime(metadata.exposureTime))
     .arg(metadata.aperture > 0 ? QString("f/%1").arg(metadata.aperture, 0, 'f', 1) : "—")
     .arg(metadata.focalLength)
     .arg(metadata.width)
     .arg(metadata.height)
     .arg(QString::fromStdString(metadata.timestamp));
    QMessageBox::information(
        this, QCoreApplication::translate("Nebulens", "图像元数据"), info);
}

void MainWindow::onAboutClicked() {
    QMessageBox::about(
        this,
        QCoreApplication::translate("Nebulens", "关于 Nebulens"),
        QCoreApplication::translate("Nebulens", "Nebulens\n"
        "版本 " STARPROCESSOR_VERSION "\n"
        "星空影像工作台\n"
        "MIT License")
    );
}

void MainWindow::publishReport(const ProcessingReport& report) {
    m_reports[m_scene] = report;
    m_paramsPanel->setProcessingReport(report.summary, report.details, report.path);
}

void MainWindow::onProcessClicked() {
    if (m_worker) {
        m_worker->requestCancel();
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "正在安全停止..."));
        return;
    }
    if (m_exportWorker) {
        m_exportWorker->requestCancel();
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "正在取消导出..."));
        return;
    }
    startProcessing(false);
}

void MainWindow::startProcessing(bool allowGroundOnly) {
    if (processingActive() || m_maskPreviewWorker) return;
    if (m_previewPanel->maskRefinementActive()) {
        statusBar()->showMessage(
            QCoreApplication::translate("Nebulens", "请等待地景蒙版精修完成"), 3000);
        return;
    }

    // 1. 收集文件
    auto files = m_projectPanel->includedFilePaths();
    if (files.size() < requiredFrameCount()) {
        QMessageBox::warning(
            this, "处理",
            requiredFrameCount() == 1
                ? QCoreApplication::translate("Nebulens", "请先导入 1 张 RAW 图像")
                : requiredFrameCount() == 3
                    ? (m_scene == ProcessingScene::StarTrail
                           ? QCoreApplication::translate("Nebulens", "星轨合成需要至少 3 张未排除的固定机位 RAW 图像")
                           : QCoreApplication::translate("Nebulens", "延时降噪需要至少 3 张未排除的 RAW 图像"))
                    : QCoreApplication::translate("Nebulens", "需要至少 2 张未排除的图像才能开始处理"));
        return;
    }
    if (m_scene == ProcessingScene::SingleFrame) {
        const QString source = effectiveSingleFrameSource();
        if (source.isEmpty()) {
            updateProjectReadiness();
            return;
        }
        files = {source};
    }
    if (m_scene == ProcessingScene::DeepSky &&
        !m_paramsPanel->deepSkyCalibrationInputsComplete()) {
        QMessageBox::warning(
            this, QCoreApplication::translate("Nebulens", "深空校准来源不完整"),
            QCoreApplication::translate("Nebulens",
                "Dark 与 Flat 各需要至少 3 张 RAW 或一个 Master；"
                "生成 Master Flat 时还需 Bias 或同曝光 Dark Flat 二选一。"));
        return;
    }
    if (m_scene == ProcessingScene::DeepSky) {
        QSet<QString> usedPaths;
        QString duplicatePath;
        auto addUniquePaths = [&](const QStringList& paths) {
            for (const QString& path : paths) {
                if (path.isEmpty()) continue;
                QString identity = QFileInfo(path).canonicalFilePath();
                if (identity.isEmpty()) {
                    identity = QFileInfo(path).absoluteFilePath();
                }
                if (usedPaths.contains(identity)) {
                    duplicatePath = path;
                    return false;
                }
                usedPaths.insert(identity);
            }
            return true;
        };
        if (!addUniquePaths(files) ||
            !addUniquePaths(m_paramsPanel->darkFramePaths()) ||
            !addUniquePaths(m_paramsPanel->flatFramePaths()) ||
            !addUniquePaths(m_paramsPanel->biasFramePaths()) ||
            !addUniquePaths(m_paramsPanel->darkFlatFramePaths()) ||
            !addUniquePaths({m_paramsPanel->masterDarkPath()}) ||
            !addUniquePaths({m_paramsPanel->masterFlatPath()}) ||
            !addUniquePaths({m_paramsPanel->masterBiasPath()}) ||
            !addUniquePaths({m_paramsPanel->masterDarkFlatPath()})) {
            QMessageBox::warning(
                this, QCoreApplication::translate("Nebulens", "校准素材重复"),
                QCoreApplication::translate("Nebulens",
                    "同一个文件不能同时作为 Light 或多个校准角色：\n%1")
                    .arg(QFileInfo(duplicatePath).fileName()));
            return;
        }
    }

    const ProcessingScene scene = m_scene;
    refreshInputRevision(true);
    validateGraySample();
    const FinishingOptions finish = JobConfiguration::finishing(m_scene, *m_paramsPanel);
    const bool applyEditedMask = useEditedMask();
    QString refFrame = scenePolicy(m_scene).alignsStack ? effectiveReferenceFrame() : QString();
    if (applyEditedMask) {
        if (refFrame.isEmpty()) {
            // The edited mask is expressed in one source frame's
            // coordinates. Pin automatic selection to that frame so the
            // previewed horizon and formal blend use the same geometry.
            refFrame = m_mask.reference;
        } else if (refFrame != m_mask.reference) {
            QMessageBox::warning(
                this, QCoreApplication::translate("Nebulens", "地景蒙版参考帧已变化"),
                QCoreApplication::translate("Nebulens",
                    "当前修补蒙版来自 %1，但处理参考帧为 %2。"
                    "请重新检测并修补地景。")
                    .arg(QFileInfo(m_mask.reference).fileName(),
                         QFileInfo(refFrame).fileName()));
            return;
        }
    }

    // Avoid competing with the full task for memory, but leave the preview
    // undisturbed when validation rejects the run.
    cancelPendingCanvasLoads();
    cancelQuickPreview(true);
    m_paramsPanel->saveCurrentSettings();

    auto params = JobConfiguration::capture(scene, *m_paramsPanel, finish);
    params.allowGroundOnlyTimelapse = allowGroundOnly;
    if (applyEditedMask) {
        params.editedSkyGroundMask = m_mask.pixels;
        params.editedSkyGroundMaskWidth = m_mask.width;
        params.editedSkyGroundMaskHeight = m_mask.height;
        params.editedSkyGroundMaskSourcePath = m_mask.reference;
    }

    // A new run invalidates the previous export immediately. A cancelled or
    // failed run must never leave an old result looking current.
    m_resultWasVisibleBeforeRun = m_previewPanel->isShowingResult();
    invalidateCachedResult();
    const QString upstreamSignature = currentUpstreamSignature();
    const QString processingSignature = upstreamSignature + QStringLiteral("||") +
                                        m_paramsPanel->finishingSignature();
    const QString method = params.starTrailMode
        ? (params.starTrailCometStrength > 0
               ? QCoreApplication::translate("Nebulens", "彗星拖尾 %1%").arg(params.starTrailCometStrength)
               : QCoreApplication::translate("Nebulens", "逐帧取亮"))
        : params.stackMethod;
    const int strength = params.timelapseStrength;
    m_paramsPanel->setProcessingReport(QCoreApplication::translate("Nebulens", "正在处理本次素材"));
    auto* worker = new ProcessingWorker(files, refFrame, std::move(params), this);
    m_worker = worker;
    m_workflowRail->setStageWarning(WorkflowStage::Output, false);
    m_workflowRail->setStageComplete(WorkflowStage::Output, false);
    m_toolbar->setProcessing(true);
    // Worker parameters and source paths are immutable once captured.
    // Disable their editors so the visible project always describes the
    // task currently running; preview navigation remains available.
    m_projectPanel->setEditingEnabled(false);
    m_paramsPanel->setEnabled(false);
    m_inlineProgress->setValue(0);
    m_taskStatusBar->setProgressVisible(true);
    refreshTaskActions();
    statusBar()->showMessage(
        scene == ProcessingScene::DeepSky
            ? QCoreApplication::translate("Nebulens", "正在准备 Bayer 校准")
            : QCoreApplication::translate("Nebulens", "正在准备处理"));

    connect(worker, &ProcessingWorker::phaseChanged, this,
            [this, worker, scene](ProcessingWorker::Phase phase) {
        if (m_worker != worker) return;
        using Phase = ProcessingWorker::Phase;
        WorkflowStage stage = WorkflowStage::Output;
        switch (phase) {
        case Phase::Preparation:
            stage = scene == ProcessingScene::DeepSky ? WorkflowStage::Calibration
                                                       : WorkflowStage::Assets;
            break;
        case Phase::Alignment: stage = WorkflowStage::Alignment; break;
        case Phase::Stacking: stage = WorkflowStage::Stacking; break;
        case Phase::Adjustment: stage = scene == ProcessingScene::Timelapse
                                            ? WorkflowStage::Stacking : WorkflowStage::Adjustment;
            break;
        case Phase::Output: break;
        }
        m_workflowRail->setCurrentStage(stage, true);
        setWorkflowStage(std::min(static_cast<int>(phase), 3), statusBar()->currentMessage());
    });
    connect(worker, &ProcessingWorker::stageMessage, this, [this, worker](const QString& message) {
        if (m_worker == worker) statusBar()->showMessage(message);
    });
    connect(worker, &ProcessingWorker::progress, this, [this, worker](int value) {
        if (m_worker != worker) return;
        m_inlineProgress->setValue(value);
        m_toolbar->setProgress(value);
    });
    connect(worker, &ProcessingWorker::finished, this,
            [this, worker, scene, upstreamSignature, processingSignature, method, strength]() {
        if (m_worker != worker) {
            worker->deleteLater();
            return;
        }
        QString failure;
        bool askGroundOnly = false;
        const auto report = ProcessingReport::fromJob(*worker, scene, method, strength);
        refreshInputRevision(true);
        if (processingSignature != currentProcessingSignature()) {
            finishStaleDelivery(!worker->wasCancelled() && worker->errorString().isEmpty()
                ? worker->outputFile() : QString());
        } else if (worker->wasCancelled()) {
            publishReport(report);
            restoreLastValidResultAfterFailedRun();
            setWorkflowStage(1, QCoreApplication::translate("Nebulens", "处理已取消，可调整参数后重试"));
            statusBar()->showMessage(QCoreApplication::translate(
                "Nebulens", "处理已取消"), 3000);
        } else if (worker->errorString().isEmpty()) {
            // 保留结果用于预览和再次导出。ProcessingWorker 已经把正式
            // 成片写到输出目录，这里不再额外写无上限的重复 TIFF 缓存。
            auto pixels = worker->takeStackedData();
            if (!pixels.empty())
                m_cachedStackedData = std::make_shared<const std::vector<uint16_t>>(std::move(pixels));
            m_cachedBeforePreview = worker->takeBeforePreview();
            m_cachedBeforeBlackPoint = worker->beforePreviewBlackPoint();
            m_cachedBeforeWhitePoint = worker->beforePreviewWhitePoint();
            m_cachedWidth = worker->stackedWidth();
            m_cachedHeight = worker->stackedHeight();
            m_cachedFrameCount = worker->outputFrameCount();
            std::vector<uint16_t> quickSource =
                worker->takeQuickPreviewSource();
            std::vector<uint8_t> quickMask =
                worker->takeQuickPreviewMask();
            m_quickPreviewWidth = worker->quickPreviewWidth();
            m_quickPreviewHeight = worker->quickPreviewHeight();
            if (!quickSource.empty()) {
                m_quickPreviewSource =
                    std::make_shared<const std::vector<uint16_t>>(
                        std::move(quickSource));
            }
            if (!quickMask.empty()) {
                m_quickPreviewMask =
                    std::make_shared<const std::vector<uint8_t>>(
                        std::move(quickMask));
            }
            m_lastResultScene = scene;
            m_lastProcessedSignature = processingSignature;
            m_lastProcessedUpstreamSignature = upstreamSignature;

            showBestAvailableResult();
            m_workflowRail->setStageComplete(
                WorkflowStage::Alignment, true);
            m_workflowRail->setStageComplete(
                WorkflowStage::Stacking, true);
            m_workflowRail->setStageComplete(
                WorkflowStage::Adjustment, true);
            m_workflowRail->setStageComplete(
                WorkflowStage::Output, true);
            m_lastValidResultPreview = m_previewPanel->currentImage();
            m_views[scene].preview = {};
            m_lastValidResultPreviewKey =
                QStringLiteral("result:%1:").arg(m_projectGeneration) + m_lastProcessedUpstreamSignature;
            if (scenePolicy(scene).alignsStack && effectiveReferenceFrame().isEmpty())
                m_projectPanel->setAutomaticReference(worker->selectedReferenceFrame());
            publishReport(report);
            m_paramsPanel->refreshRecentResults();
            setWorkflowStage(3, report.summary, true);
            const QStringList calibrationWarnings =
                worker->calibrationPreflightWarnings();
            const QStringList generatedMasters =
                worker->generatedMasterFiles();
            if (!generatedMasters.isEmpty()) {
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens",
                        "处理完成，已保存 %1 个 Master 到 %2")
                        .arg(generatedMasters.size())
                        .arg(QFileInfo(generatedMasters.first())
                                 .absolutePath()),
                    7000);
            }
            if (scene == ProcessingScene::DeepSky &&
                !calibrationWarnings.isEmpty()) {
                auto* advice = new QMessageBox(
                    QMessageBox::Information,
                    QCoreApplication::translate("Nebulens", "校准素材建议"),
                    QCoreApplication::translate("Nebulens",
                        "处理已经完成，但校准素材还有可改进之处。"),
                    QMessageBox::Ok, this);
                advice->setInformativeText(
                    QCoreApplication::translate("Nebulens", "• ") +
                    calibrationWarnings.join(QCoreApplication::translate("Nebulens", "\n• ")));
                advice->setAttribute(Qt::WA_DeleteOnClose);
                advice->open();
            }
        } else {
            restoreLastValidResultAfterFailedRun();
            failure = worker->errorString();
            askGroundOnly = worker->needsGroundOnlyConfirmation();
            publishReport(report);
            statusBar()->showMessage(QCoreApplication::translate(
                "Nebulens", "处理失败"), 3000);
        }
        const bool cancelled = worker->wasCancelled();
        m_worker = nullptr;
        worker->deleteLater();
        unlockTask();
        if (!failure.isEmpty() || cancelled) {
            m_workflowRail->setStageComplete(WorkflowStage::Output, false);
            m_workflowRail->setStageWarning(WorkflowStage::Output, true);
            m_workflowRail->setCurrentStage(WorkflowStage::Output, true);
        }
        if (askGroundOnly) {
            QMessageBox prompt(QMessageBox::Warning,
                QCoreApplication::translate("Nebulens", "天空未能对齐"),
                QCoreApplication::translate("Nebulens", "没有可用的天空邻帧，本次尚未写入序列。"),
                QMessageBox::Cancel, this);
            prompt.setInformativeText(QCoreApplication::translate("Nebulens",
                "可以停止并检查星点，也可以重新处理，仅为固定地景降噪。天空将保留每张原片的像素。"));
            auto* retry = prompt.addButton(QCoreApplication::translate("Nebulens", "仅处理地景"),
                                             QMessageBox::AcceptRole);
            prompt.setDefaultButton(QMessageBox::Cancel);
            prompt.exec();
            if (prompt.clickedButton() == retry && m_scene == scene &&
                processingSignature == currentProcessingSignature()) startProcessing(true);
        } else if (!failure.isEmpty()) {
            QMessageBox::warning(this, QCoreApplication::translate("Nebulens", "处理失败"), failure);
        }
    });
    worker->start();
}

void MainWindow::onExportClicked() {
    if (processingActive()) {
        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "处理完成后再导出"), 3000);
        return;
    }
    if (m_scene == ProcessingScene::Timelapse) {
        QMessageBox::information(
            this, QCoreApplication::translate("Nebulens", "延时图片序列"),
            QCoreApplication::translate("Nebulens", "处理完成时已经逐张输出整个序列，无需再次导出。"));
        return;
    }
    if (m_previewPanel->isShowingHistoryResult()) {
        QMessageBox::information(
            this, QCoreApplication::translate("Nebulens", "历史结果只读"),
            QCoreApplication::translate("Nebulens",
                "历史结果仅用于查看。按 R 返回当前会话结果后再导出。"));
        return;
    }
    if (!m_cachedStackedData) {
        QMessageBox::warning(
            this, QCoreApplication::translate("Nebulens", "导出"),
            QCoreApplication::translate(
                "Nebulens", "没有可用的堆栈结果，请先完成处理"));
        return;
    }
    refreshInputRevision(true);
    if (currentProcessingSignature() != m_lastProcessedSignature) {
        refreshExportAction();
        QMessageBox::information(
            this, QCoreApplication::translate("Nebulens", "结果需要更新"),
            QCoreApplication::translate("Nebulens", "处理参数已经改变。请重新处理后再导出，避免把旧结果误认为当前参数的结果。"));
        return;
    }

    QString outPath = m_paramsPanel->outputPath();
    if (outPath.isEmpty()) outPath = QDir::homePath() + "/Nebulens/Output";
    QDir().mkpath(outPath);

    ImageExporter::Format fmt = ImageExporter::Tiff16;
    QString ext = ".tiff";
    if (m_paramsPanel->outputFormat() == "png8") {
        fmt = ImageExporter::Png8;
        ext = ".png";
    }

    QString fileName = QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") +
        (m_scene == ProcessingScene::SingleFrame
            ? "_single_export"
            : m_scene == ProcessingScene::StarTrail
                ? "_star_trail_export" : "_stacked_export") + ext;
    QString fullPath = outPath + "/" + fileName;

    const QString processingSignature = m_lastProcessedSignature;
    auto* worker = new ExportWorker(
        m_cachedStackedData, m_cachedWidth, m_cachedHeight, fullPath, fmt, this);
    m_exportWorker = worker;
    m_projectPanel->setEditingEnabled(false);
    m_paramsPanel->setEnabled(false);
    m_toolbar->setProcessing(true);
    refreshTaskActions();
    m_inlineProgress->setRange(0, 100);
    m_taskStatusBar->setProgressVisible(false);
    statusBar()->showMessage(QCoreApplication::translate("Nebulens", "正在导出 %1...").arg(fileName));

    connect(worker, &ExportWorker::finished, this,
            [this, worker, processingSignature]() {
                if (m_exportWorker != worker) {
                    worker->deleteLater();
                    return;
                }
                const QString savedPath = worker->succeeded() ? worker->outputPath() : QString();
                QString success;
                QString failure;
                refreshInputRevision(true);
                if (processingSignature != currentProcessingSignature()) {
                    finishStaleDelivery(savedPath);
                } else {
                    if (!savedPath.isEmpty()) {
                        m_paramsPanel->refreshRecentResults();
                        success = QCoreApplication::translate("Nebulens", "已导出到：%1").arg(savedPath);
                        statusBar()->showMessage(success, 5000);
                    } else if (worker->wasCancelled()) {
                        statusBar()->showMessage(QCoreApplication::translate("Nebulens", "导出已取消"), 3000);
                    } else {
                        failure = QCoreApplication::translate("Nebulens", "无法写入文件，请检查输出目录权限");
                        statusBar()->showMessage(failure, 5000);
                    }
                }
                m_exportWorker = nullptr;
                worker->deleteLater();
                unlockTask();
                if (!success.isEmpty()) {
                    QMessageBox::information(this, QCoreApplication::translate("Nebulens", "导出成功"), success);
                } else if (!failure.isEmpty()) {
                    QMessageBox::warning(this, QCoreApplication::translate("Nebulens", "导出失败"), failure);
                }
            });
    worker->start();
}

void MainWindow::onSettingsClicked() {
    auto* dialog = new QDialog(this);
    dialog->setWindowTitle(
        QCoreApplication::translate("Nebulens", "设置"));
    dialog->setFixedSize(520, 252);

    auto* layout = new QVBoxLayout(dialog);
    layout->setSpacing(16);
    layout->setContentsMargins(20, 20, 20, 20);

    auto* title = new QLabel(QCoreApplication::translate("Nebulens", "应用设置"), dialog);
    title->setProperty(
        StyleTokens::Properties::kTextRole,
        StyleTokens::Properties::kTitle);
    layout->addWidget(title);

    QSettings settings("StarProcessor", "App");
    const QString currentLanguage = AppLocalization::preferredLanguage();
    auto* languageRow = new QHBoxLayout();
    auto* languageLabel = new QLabel(
        QCoreApplication::translate("Nebulens", "界面语言:"), dialog);
    languageLabel->setFixedWidth(82);
    auto* languageCombo = new QComboBox(dialog);
    languageCombo->addItem(
        QCoreApplication::translate("Nebulens", "简体中文"),
        QString::fromLatin1(AppLocalization::kSimplifiedChinese));
    languageCombo->addItem(
        QStringLiteral("English"),
        QString::fromLatin1(AppLocalization::kEnglish));
    const int languageIndex = languageCombo->findData(currentLanguage);
    languageCombo->setCurrentIndex(std::max(0, languageIndex));
    languageRow->addWidget(languageLabel);
    languageRow->addWidget(languageCombo, 1);
    layout->addLayout(languageRow);

    auto* languageNote = new QLabel(
        QCoreApplication::translate(
            "Nebulens", "语言切换将在重启应用后完整生效。"), dialog);
    languageNote->setProperty(
        StyleTokens::Properties::kTextRole,
        StyleTokens::Properties::kCaption);
    layout->addWidget(languageNote);

    // 输出目录
    auto* outDirRow = new QHBoxLayout();
    auto* outDirLabel = new QLabel(
        QCoreApplication::translate("Nebulens", "输出目录:"), dialog);
    outDirLabel->setFixedWidth(82);
    QString defaultOutDir = settings.value(
        "outputPath", QDir::homePath() + "/Nebulens/Output").toString();
    auto* outDirEdit = new QLineEdit(defaultOutDir, dialog);
    outDirEdit->setReadOnly(true);
    auto* outDirBtn = new QPushButton(dialog);
    outDirBtn->setIcon(
        UiAssets::icon(
            UiAssets::Glyph::Folder,
            StyleTokens::Colors::fromHex(
                StyleTokens::Colors::kTextSecondary)));
    outDirBtn->setToolTip(QCoreApplication::translate("Nebulens", "选择输出目录"));
    outDirBtn->setFixedSize(28, 28);
    outDirBtn->setProperty(
        StyleTokens::Properties::kVariant,
        StyleTokens::Properties::kIcon);
    connect(outDirBtn, &QPushButton::clicked, this, [this, outDirEdit]() {
        QString dir = FileDialogUtils::getExistingDirectory(
            this,
            QCoreApplication::translate("Nebulens", "选择输出目录"),
            outDirEdit->text());
        if (!dir.isEmpty()) outDirEdit->setText(dir);
    });
    outDirRow->addWidget(outDirLabel);
    outDirRow->addWidget(outDirEdit, 1);
    outDirRow->addWidget(outDirBtn);
    layout->addLayout(outDirRow);

    layout->addStretch();

    // 底部按钮
    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch();
    auto* cancelBtn = new QPushButton(
        QCoreApplication::translate("Nebulens", "取消"), dialog);
    connect(cancelBtn, &QPushButton::clicked,
            dialog, &QDialog::reject);
    btnRow->addWidget(cancelBtn);
    auto* okBtn = new QPushButton(
        QCoreApplication::translate("Nebulens", "确定"), dialog);
    okBtn->setProperty(
        StyleTokens::Properties::kVariant,
        StyleTokens::Properties::kPrimary);
    connect(okBtn, &QPushButton::clicked, dialog,
            [this, dialog, outDirEdit, languageCombo,
             currentLanguage]() {
        QSettings s("StarProcessor", "App");
        s.setValue("outputPath", outDirEdit->text());
        // 同步更新参数面板的输出路径（无需重启即生效）
        if (m_paramsPanel) {
            m_paramsPanel->setOutputPath(outDirEdit->text());
        }
        const QString selectedLanguage =
            languageCombo->currentData().toString();
        const bool languageChanged = selectedLanguage != currentLanguage;
        if (languageChanged) {
            AppLocalization::setPreferredLanguage(selectedLanguage);
        }
        dialog->accept();

        if (!languageChanged) return;
        QMessageBox restartPrompt(this);
        restartPrompt.setWindowTitle(QCoreApplication::translate(
            "Nebulens", "切换界面语言"));
        restartPrompt.setText(QCoreApplication::translate(
            "Nebulens",
            "需要重启 Nebulens 才能统一更新全部界面和文件对话框。"
            "当前项目不会自动保存。"));
        auto* restartButton = restartPrompt.addButton(
            QCoreApplication::translate("Nebulens", "立即重启"),
            QMessageBox::AcceptRole);
        restartPrompt.addButton(
            QCoreApplication::translate("Nebulens", "稍后"),
            QMessageBox::RejectRole);
        restartPrompt.exec();
        if (restartPrompt.clickedButton() == restartButton) {
            if (AppLocalization::restartApplication()) {
                qApp->quit();
            } else {
                QMessageBox::warning(
                    this,
                    QCoreApplication::translate(
                        "Nebulens", "无法重启应用"),
                    QCoreApplication::translate(
                        "Nebulens", "请手动退出并重新打开 Nebulens。"));
            }
        }
    });
    btnRow->addWidget(okBtn);
    layout->addLayout(btnRow);

    dialog->exec();
    dialog->deleteLater();
}

void MainWindow::showShortcutsDialog() {
    QMessageBox::information(
        this, QCoreApplication::translate("Nebulens", "快捷键"),
        QCoreApplication::translate("Nebulens",
            "导入文件    Cmd/Ctrl+O\n"
            "导入目录    Shift+Cmd/Ctrl+O\n"
            "处理/取消   Cmd/Ctrl+Return\n"
            "导出结果    Cmd/Ctrl+E\n\n"
            "适应视图    F\n"
            "实际像素    1\n"
            "缩放        + / -\n"
            "循环对比    B\n"
            "直接分屏    Shift+B\n"
            "蒙版叠加    M\n"
            "返回结果    R\n"
            "灰点吸管    G\n"
            "排除/恢复   Space\n"
            "笔刷大小    [ / ]\n"
            "退出工具    Esc"));
}

void MainWindow::cancelPendingCanvasLoads() {
    ++m_canvasGeneration;
    if (m_historyPreviewWorker) m_historyPreviewWorker->requestInterruption();
    if (m_maskPreviewWorker) m_maskPreviewWorker->requestInterruption();
}

void MainWindow::loadRecentResultPreview(const QString& path) {
    if (path.isEmpty() || !QFileInfo::exists(path)) return;
    if (m_historyPreviewWorker) {
        statusBar()->showMessage(
            QCoreApplication::translate("Nebulens", "正在载入另一张历史结果，请稍候"), 3000);
        return;
    }
    cancelPendingCanvasLoads();
    cancelQuickPreview(false);
    auto* worker = new HistoryPreviewWorker(path, this);
    const uint64_t generation = m_canvasGeneration;
    m_historyPreviewWorker = worker;
    statusBar()->showMessage(
        QCoreApplication::translate("Nebulens", "正在载入历史结果：%1")
            .arg(QFileInfo(path).fileName()));
    connect(worker, &HistoryPreviewWorker::loaded, this,
            [this, worker, generation](const QString& loadedPath,
                           const QImage& preview) {
                if (m_historyPreviewWorker != worker || generation != m_canvasGeneration) return;
                m_previewPanel->loadImage(
                    preview, QStringLiteral("history:") + loadedPath);
                m_previewPanel->setResultAvailable(
                    !m_lastValidResultPreview.isNull(),
                    false);
                refreshExportAction();
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens", "历史结果只读预览 · %1")
                        .arg(QFileInfo(loadedPath).fileName()), 5000);
            });
    connect(worker, &HistoryPreviewWorker::failed, this,
            [this, worker, generation](const QString& failedPath,
                           const QString& reason) {
                if (m_historyPreviewWorker != worker || generation != m_canvasGeneration) return;
                statusBar()->showMessage(
                    QCoreApplication::translate("Nebulens", "历史结果载入失败：%1 · %2")
                        .arg(QFileInfo(failedPath).fileName(), reason),
                    5000);
            });
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_historyPreviewWorker == worker) {
            m_historyPreviewWorker = nullptr;
        }
        worker->deleteLater();
    });
    worker->start();
}
