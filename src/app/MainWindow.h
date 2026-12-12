#pragma once

#include "app/ProcessingReport.h"
#include "ui/WorkflowRail.h"

#include <QImage>
#include <QMainWindow>
#include <QSet>
#include <QStringList>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

class QAction;
class ExportWorker;
class HistoryPreviewWorker;
class QLabel;
class MaskPreviewWorker;
class ParamsPanel;
class PreviewPanel;
class ProcessingWorker;
class ProjectPanel;
class QProgressBar;
class QPushButton;
class QSplitter;
class QTimer;
class QuickPreviewWorker;
class TaskStatusBar;
class Toolbar;
class UpdateManager;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    void importFiles(const QStringList& paths);
    void selectStartupScene(ProcessingScene scene);
    void selectStartupInspectorOutput();
    void selectStartupWorkflowStage(WorkflowStage stage);
    void loadStartupHistory(const QString& path);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    bool handleSingleKeyShortcut(QKeyEvent* event);
    void setupCentralWidget();
    void resetProject();
    void refreshTaskActions();
    void refreshExportAction();
    void finishStaleDelivery(const QString& savedPath);
    void unlockTask();
    QString sceneName() const;
    int requiredFrameCount() const;
    void activateScene(ProcessingScene scene, bool resetParameters = true);
    void updateProjectReadiness();
    void startProcessing(bool allowGroundOnly);
    void publishReport(const ProcessingReport& report);
    std::map<ProcessingScene, ProcessingReport> m_reports;
    void setupMenuBar();
    void setupStatusBar();
    void setWorkflowStage(int stage, const QString& status, bool complete = false);
    void setupConnections();
    static QString formatExposureTime(double seconds);
    bool processingActive() const;
    QString effectiveReferenceFrame() const;
    QString effectiveSingleFrameSource() const;
    bool discardEditedMaskForDifferentReference();
    QString currentUpstreamSignature() const;
    QString currentProcessingSignature() const;
    void handleProcessingParametersChanged();
    bool quickPreviewEligible() const;
    bool currentQuickPreviewAvailable() const;
    void showBestAvailableResult();
    void cancelQuickPreview(bool waitForDone);
    void scheduleQuickPreview();
    void startQuickPreview();
    void invalidateCachedResult();
    void markCachedResultStale(const QString& reason);
    void restoreLastValidResultAfterFailedRun();

private slots:
    void onImportClicked();
    void onImportFolderClicked();
    void onViewMetadata(const QString& filePath);
    void onAboutClicked();
    void onProcessClicked();
    void onExportClicked();
    void onSettingsClicked();
    void showShortcutsDialog();
    void cancelPendingCanvasLoads();
    void loadRecentResultPreview(const QString& path);

private:
    QAction* m_clearAction = nullptr;
    QAction* m_removeAction = nullptr;
    QAction* m_startAction = nullptr;
    QAction* m_exportAction = nullptr;
    bool m_resettingProject = false;
    uint64_t m_canvasGeneration = 0;
    uint64_t m_projectGeneration = 0;
    Toolbar* m_toolbar = nullptr;
    WorkflowRail* m_workflowRail = nullptr;
    QSplitter* m_contentSplitter = nullptr;
    ProjectPanel* m_projectPanel = nullptr;
    PreviewPanel* m_previewPanel = nullptr;
    ParamsPanel* m_paramsPanel = nullptr;
    QProgressBar* m_inlineProgress = nullptr;
    TaskStatusBar* m_taskStatusBar = nullptr;
    QLabel* m_pixelInfoLabel = nullptr;
    QPushButton* m_undoRemoveBtn = nullptr;
    ProcessingScene m_scene = ProcessingScene::Nightscape;
    ProcessingScene m_lastResultScene = ProcessingScene::Nightscape;
    bool m_sceneActive = false;
    bool m_switchingScene = false;
    bool m_panelWidthCustomized = false;
    struct MaskDraft {
        std::vector<uint8_t> pixels;
        int width = 0;
        int height = 0;
        QStringList sources;
        QString reference;
        uint64_t revision = 0;
    };
    struct SceneView {
        QString graySampleKey;
        MaskDraft mask;
        WorkflowStage stage = WorkflowStage::Assets;
        QImage preview;
        QString key;
        bool viewingResult = false;
    };
    // Keep one full-resolution result globally. Other scenes retain only
    // bounded read-only proxies and their view keys, never RAW buffers.
    std::map<ProcessingScene, SceneView> m_views;
    QString m_inputRevision;
    QStringList m_inputPaths;
    void refreshInputRevision(bool force = false);
    void resizeEvent(QResizeEvent* event) override;
    bool m_readyToProcess = false;
    QAction* m_beforeAfterAction = nullptr;
    UpdateManager* m_updateManager = nullptr;
    ProcessingWorker* m_worker = nullptr;
    MaskPreviewWorker* m_maskPreviewWorker = nullptr;
    QuickPreviewWorker* m_quickPreviewWorker = nullptr;
    ExportWorker* m_exportWorker = nullptr;
    HistoryPreviewWorker* m_historyPreviewWorker = nullptr;
    QTimer* m_quickPreviewTimer = nullptr;
    uint64_t m_quickPreviewGeneration = 0;
    uint64_t m_maskVersion = 0;
    MaskDraft m_mask;
    bool automaticMaskEnabled() const;
    bool useEditedMask() const;
    void syncMaskOverlay();
    void validateGraySample();
    QString m_maskOverlaySourceFile;
    bool m_quickPreviewPending = false;

    // 缓存最后一次堆栈结果（用于导出）
    std::shared_ptr<const std::vector<uint16_t>> m_cachedStackedData;
    QImage m_cachedBeforePreview;
    uint16_t m_cachedBeforeBlackPoint = 0;
    uint16_t m_cachedBeforeWhitePoint = 65535;
    int m_cachedWidth = 0;
    int m_cachedHeight = 0;
    int m_cachedFrameCount = 0;
    std::shared_ptr<const std::vector<uint16_t>> m_quickPreviewSource;
    std::shared_ptr<const std::vector<uint8_t>> m_quickPreviewMask;
    std::vector<uint16_t> m_cachedQuickPreviewResult;
    QImage m_lastValidResultPreview;
    QString m_lastValidResultPreviewKey;
    bool m_resultWasVisibleBeforeRun = false;
    int m_quickPreviewWidth = 0;
    int m_quickPreviewHeight = 0;
    QString m_quickPreviewSignature;
    QString m_lastProcessedSignature;
    QString m_lastProcessedUpstreamSignature;
};
