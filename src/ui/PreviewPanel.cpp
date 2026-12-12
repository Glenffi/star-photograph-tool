#include "PreviewPanel.h"
#include "StyleTokens.h"
#include "UiAssets.h"
#include "../core/RawImageLoader.h"
#include "../core/SkyGroundMask.h"
#include <QColorSpace>
#include <QCoreApplication>
#include <QScrollArea>
#include <QFrame>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QButtonGroup>
#include <QPointer>
#include <QMetaObject>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QScrollBar>
#include <QSlider>
#include <QFileInfo>
#include <QDebug>
#include <QPainter>
#include <QPaintEvent>
#include <QTimer>
#include <QVariantAnimation>
#include <QSignalBlocker>
#include <QKeyEvent>
#include <QStyle>
#include <QStylePainter>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

constexpr int kPreviewSideInset = StyleTokens::Spacing::kCanvasPadding;
constexpr int kPreviewVerticalInset = StyleTokens::Spacing::kBase;

class PreviewScrollArea final : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

    bool setCanvasInsets(int top, int bottom) {
        const QMargins margins(0, top, 0, bottom);
        if (viewportMargins() == margins) return false;
        setViewportMargins(margins);
        return true;
    }
};

class PreviewFileNameLabel final : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this);
        const QRect bounds = contentsRect();
        painter.drawItemText(bounds, Qt::AlignLeading | Qt::AlignVCenter,
            palette(), isEnabled(),
            fontMetrics().elidedText(text(), Qt::ElideLeft, bounds.width()),
            QPalette::WindowText);
    }
};

QColor tokenColor(const char* value) {
    return StyleTokens::Colors::fromHex(value);
}

void setButtonVariant(QPushButton* button, const char* variant) {
    if (!button) return;
    button->setProperty(StyleTokens::Properties::kVariant,
                        QString::fromLatin1(variant));
    button->style()->unpolish(button);
    button->style()->polish(button);
}

QImage srgbImage(const PreviewImage8& preview) {
    if (preview.rgb.empty()) return {};
    const QImage borrowed(preview.rgb.data(), preview.width, preview.height,
                          preview.width * 3, QImage::Format_RGB888);
    QImage image = borrowed.copy();
    image.setColorSpace(QColorSpace::SRgb);
    return image;
}

QPointF devicePixelOrigin(QPointF position) {
    return QPointF(std::floor(position.x() + 0.5), std::floor(position.y() + 0.5));
}

} // namespace

class PreviewPanel::ImageLabel final : public QLabel {
public:
    ImageLabel(PreviewPanel* panel, QWidget* parent)
        : QLabel(parent), m_panel(panel) {}

protected:
    void paintEvent(QPaintEvent* event) override {
        if (!m_panel->inspectingOriginalPixels()) {
            QLabel::paintEvent(event);
            return;
        }
        QPainter painter(this);
        m_panel->paintOriginalPixels(painter, event->rect());
    }

private:
    PreviewPanel* m_panel;
};

PreviewPanel::PreviewPanel(QWidget* parent)
    : QWidget(parent)
{
    m_previewPool.setMaxThreadCount(1);
    m_previewPool.setExpiryTimeout(30000);
    setupUI();
}

PreviewPanel::~PreviewPanel() {
    ++m_previewGeneration;
    m_previewPool.clear();
    m_previewPool.waitForDone();
}

void PreviewPanel::setupUI() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_canvasHost = new QWidget(this);
    m_canvasHost->setObjectName("previewCanvas");
    m_canvasHost->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kCanvas);
    m_canvasHost->installEventFilter(this);

    setupEmptyState();
    setupImageView();
    auto* contentStack = new QStackedLayout(m_canvasHost);
    contentStack->setContentsMargins(0, 0, 0, 0);
    contentStack->setStackingMode(QStackedLayout::StackAll);
    contentStack->addWidget(m_emptyState);
    contentStack->addWidget(m_scrollArea);
    m_scrollArea->setVisible(false);
    layout->addWidget(m_canvasHost, 1);

    setupTopBar();
    setupBottomBar();
    m_resultSummary = new QWidget(m_canvasHost);
    m_resultSummary->setObjectName(QStringLiteral("resultSummaryOverlay"));
    m_resultSummary->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kOverlay);
    m_resultSummary->setAttribute(Qt::WA_StyledBackground);
    auto* summaryLayout = new QVBoxLayout(m_resultSummary);
    summaryLayout->setContentsMargins(12, 8, 12, 8);
    m_resultSummaryLabel = new QLabel(m_resultSummary);
    m_resultSummaryLabel->setTextFormat(Qt::PlainText);
    m_resultSummaryLabel->setWordWrap(true);
    m_resultSummaryLabel->setProperty(
        StyleTokens::Properties::kTextRole,
        StyleTokens::Properties::kMono);
    summaryLayout->addWidget(m_resultSummaryLabel);
    m_resultSummary->hide();
    m_resultSummaryTimer = new QTimer(this);
    m_resultSummaryTimer->setSingleShot(true);
    m_resultSummaryTimer->setInterval(3500);
    connect(m_resultSummaryTimer, &QTimer::timeout, this, [this]() {
        m_resultSummary->hide();
        positionCanvasOverlays();
    });
    m_topBar->raise();
    m_maskEditControls->raise();
    m_bottomBar->raise();
    m_resultSummary->raise();
}

void PreviewPanel::setupTopBar() {
    m_topBar = new QWidget(m_canvasHost);
    m_topBar->setObjectName("previewFloatingToolbar");
    m_topBar->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kOverlay);
    m_topBar->setAttribute(Qt::WA_StyledBackground);
    m_topBar->setVisible(false);

    auto* toolsLayout = new QHBoxLayout(m_topBar);
    toolsLayout->setContentsMargins(4, 2, 4, 2);
    toolsLayout->setSpacing(4);
    m_zoomTools = new QWidget(m_topBar);
    m_inspectionTools = new QWidget(m_topBar);
    auto* zoomLayout = new QHBoxLayout(m_zoomTools);
    auto* inspectionLayout = new QHBoxLayout(m_inspectionTools);
    for (auto* group : {zoomLayout, inspectionLayout}) {
        group->setContentsMargins(0, 0, 0, 0);
        group->setSpacing(4);
    }
    toolsLayout->addWidget(m_zoomTools, 0, Qt::AlignHCenter);
    toolsLayout->addWidget(m_inspectionTools, 0, Qt::AlignHCenter);

    auto createToolBtn = [](QWidget* parent, const QString& text,
                            const QString& tooltip) -> QPushButton* {
        auto* btn = new QPushButton(text, parent);
        btn->setToolTip(tooltip);
        btn->setAccessibleName(tooltip);
        btn->setProperty(StyleTokens::Properties::kVariant,
                         StyleTokens::Properties::kGhost);
        btn->setProperty(StyleTokens::Properties::kSizeRole, "previewTool");
        btn->setFocusPolicy(Qt::StrongFocus);
        btn->setIconSize(QSize(16, 16));
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    m_resultBtn = createToolBtn(m_topBar, QString(),
                                QCoreApplication::translate("Nebulens", "回到当前处理结果 (R)"));
    m_resultBtn->setProperty(StyleTokens::Properties::kVariant, StyleTokens::Properties::kIcon);
    m_resultBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::Result,
        tokenColor(StyleTokens::Colors::kAccent)));
    m_resultBtn->setVisible(false);
    connect(m_resultBtn, &QPushButton::clicked,
            this, &PreviewPanel::resultRequested);
    zoomLayout->addWidget(m_resultBtn);

    m_resultStateLabel = new QLabel(m_canvasHost);
    m_resultStateLabel->setObjectName(QStringLiteral("previewResultState"));
    m_resultStateLabel->setTextFormat(Qt::PlainText);
    m_resultStateLabel->setWordWrap(true);
    m_resultStateLabel->setProperty(
        StyleTokens::Properties::kTextRole,
        StyleTokens::Properties::kCaption);
    m_resultStateLabel->setProperty(
        StyleTokens::Properties::kStatusRole,
        StyleTokens::Properties::kWarning);
    m_resultStateLabel->hide();

    m_fitBtn = createToolBtn(m_topBar, QString(),
                             QCoreApplication::translate("Nebulens", "适应视图 (F)"));
    m_fitBtn->setProperty(StyleTokens::Properties::kVariant,
                          StyleTokens::Properties::kIcon);
    m_fitBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::Fit,
        tokenColor(StyleTokens::Colors::kTextSecondary)));
    connect(m_fitBtn, &QPushButton::clicked, this, &PreviewPanel::onFitView);
    zoomLayout->addWidget(m_fitBtn);

    m_zoom100Btn = createToolBtn(m_topBar, "100%",
                                 QCoreApplication::translate("Nebulens", "预览 100% (1)"));
    m_zoom100Btn->setObjectName("previewZoom100");
    m_zoom100Btn->setCheckable(true);
    connect(m_zoom100Btn, &QPushButton::clicked, this, &PreviewPanel::onZoom100);
    zoomLayout->addWidget(m_zoom100Btn);

    m_zoomOutBtn = createToolBtn(m_topBar, QString(), QCoreApplication::translate("Nebulens", "缩小 (-)"));
    m_zoomOutBtn->setProperty(StyleTokens::Properties::kVariant,
                              StyleTokens::Properties::kIcon);
    m_zoomOutBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::ZoomOut,
        tokenColor(StyleTokens::Colors::kTextSecondary)));
    connect(m_zoomOutBtn, &QPushButton::clicked, this, &PreviewPanel::onZoomOut);
    zoomLayout->addWidget(m_zoomOutBtn);

    m_zoomInBtn = createToolBtn(m_topBar, QString(), QCoreApplication::translate("Nebulens", "放大 (+)"));
    m_zoomInBtn->setObjectName("previewZoomIn");
    m_zoomInBtn->setProperty(StyleTokens::Properties::kVariant,
                             StyleTokens::Properties::kIcon);
    m_zoomInBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::ZoomIn,
        tokenColor(StyleTokens::Colors::kTextSecondary)));
    connect(m_zoomInBtn, &QPushButton::clicked, this, &PreviewPanel::onZoomIn);
    zoomLayout->addWidget(m_zoomInBtn);

    m_zoomLabel = new QLabel("100%", m_topBar);
    m_zoomLabel->setProperty(StyleTokens::Properties::kTextRole,
                             StyleTokens::Properties::kMono);
    m_zoomLabel->setMinimumWidth(42);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    zoomLayout->addWidget(m_zoomLabel);

    // 蒙版编辑工具在主浮层下独立排列，避免窄画布时挤压缩放控件。
    m_maskEditControls = new QWidget(m_canvasHost);
    m_maskEditControls->setObjectName("previewMaskToolbar");
    m_maskEditControls->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kOverlay);
    m_maskEditControls->setAttribute(Qt::WA_StyledBackground);
    auto* maskLayout = new QHBoxLayout(m_maskEditControls);
    maskLayout->setContentsMargins(4, 2, 4, 2);
    maskLayout->setSpacing(4);
    m_maskBrushBtn = createToolBtn(m_maskEditControls,
        QCoreApplication::translate("Nebulens", "修补地景"),
        QCoreApplication::translate("Nebulens", "粗略涂过漏检地景，松手后自动贴合真实边缘"));
    m_maskBrushBtn->setObjectName("maskGroundHintButton");
    m_maskBrushBtn->setIcon(
        UiAssets::icon(UiAssets::Glyph::Brush,
                       tokenColor(StyleTokens::Colors::kWarning)));
    m_maskBrushBtn->setCheckable(true);
    m_maskBrushBtn->setChecked(true);
    connect(m_maskBrushBtn, &QPushButton::toggled, this,
            [this](bool checked) {
                m_maskEditingActive = checked && !m_initialMask.empty();
                updateImageCursor();
            });
    maskLayout->addWidget(m_maskBrushBtn);

    m_maskBrushSize = new QSlider(Qt::Horizontal, m_maskEditControls);
    m_maskBrushSize->setObjectName("maskGroundHintSize");
    m_maskBrushSize->setRange(8, 120);
    m_maskBrushSize->setValue(36);
    m_maskBrushSize->setFixedWidth(84);
    m_maskBrushSize->setToolTip(QCoreApplication::translate("Nebulens", "粗略提示笔刷直径"));
    m_maskBrushSize->setAccessibleName(m_maskBrushSize->toolTip());
    maskLayout->addWidget(m_maskBrushSize);
    m_maskBrushSizeLabel = new QLabel("36 px", m_maskEditControls);
    m_maskBrushSizeLabel->setProperty(StyleTokens::Properties::kTextRole,
                                      StyleTokens::Properties::kMono);
    m_maskBrushSizeLabel->setProperty(StyleTokens::Properties::kStatusRole,
                                      StyleTokens::Properties::kWarning);
    m_maskBrushSizeLabel->setFixedWidth(StyleTokens::Controls::kSliderValueWidth);
    m_maskBrushSizeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    connect(m_maskBrushSize, &QSlider::valueChanged, this,
            [this](int value) {
                m_maskBrushSizeLabel->setText(QString("%1 px").arg(value));
            });
    maskLayout->addWidget(m_maskBrushSizeLabel);

    m_maskUndoBtn = createToolBtn(m_maskEditControls, QString(),
                                  QCoreApplication::translate("Nebulens", "撤销上一笔"));
    m_maskUndoBtn->setProperty(StyleTokens::Properties::kVariant,
                               StyleTokens::Properties::kIcon);
    m_maskUndoBtn->setObjectName("maskGroundHintUndo");
    m_maskUndoBtn->setIcon(
        UiAssets::icon(UiAssets::Glyph::Undo,
                       tokenColor(StyleTokens::Colors::kTextSecondary)));
    connect(m_maskUndoBtn, &QPushButton::clicked,
            this, &PreviewPanel::undoGroundHint);
    maskLayout->addWidget(m_maskUndoBtn);
    m_maskResetBtn = createToolBtn(m_maskEditControls, QString(),
                                   QCoreApplication::translate("Nebulens", "恢复自动检测"));
    m_maskResetBtn->setProperty(StyleTokens::Properties::kVariant,
                                StyleTokens::Properties::kIcon);
    m_maskResetBtn->setObjectName("maskGroundHintReset");
    m_maskResetBtn->setIcon(
        UiAssets::icon(UiAssets::Glyph::Reset,
                       tokenColor(StyleTokens::Colors::kTextSecondary)));
    connect(m_maskResetBtn, &QPushButton::clicked,
            this, &PreviewPanel::resetGroundHints);
    maskLayout->addWidget(m_maskResetBtn);
    m_maskDoneBtn = createToolBtn(m_maskEditControls, QString(),
                                  QCoreApplication::translate("Nebulens", "完成蒙版修补"));
    m_maskDoneBtn->setProperty(StyleTokens::Properties::kVariant,
                               StyleTokens::Properties::kIcon);
    m_maskDoneBtn->setObjectName("maskGroundHintDone");
    m_maskDoneBtn->setIcon(
        UiAssets::icon(UiAssets::Glyph::Done,
                       tokenColor(StyleTokens::Colors::kOk)));
    connect(m_maskDoneBtn, &QPushButton::clicked, this, [this]() {
        m_maskBrushBtn->setChecked(false);
    });
    maskLayout->addWidget(m_maskDoneBtn);
    m_maskEditControls->setVisible(false);

    // 有真实的堆栈前预览后才显示三个比较模式。
    m_compareControl = new QWidget(m_topBar);
    m_compareControl->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kRaised);
    auto* compareLayout = new QHBoxLayout(m_compareControl);
    compareLayout->setContentsMargins(0, 0, 0, 0);
    compareLayout->setSpacing(0);
    m_viewModeGroup = new QButtonGroup(this);
    m_viewModeGroup->setExclusive(true);
    m_beforeBtn = new QPushButton(QCoreApplication::translate("Nebulens", "处理前"), m_compareControl);
    m_afterBtn = new QPushButton(QCoreApplication::translate("Nebulens", "处理后"), m_compareControl);
    m_splitBtn = new QPushButton(QCoreApplication::translate("Nebulens", "分屏"), m_compareControl);
    m_beforeBtn->setObjectName("previewBefore");
    m_afterBtn->setObjectName("previewAfter");
    m_splitBtn->setObjectName("previewSplit");
    for (QPushButton* button : {m_beforeBtn, m_afterBtn, m_splitBtn}) {
        button->setCheckable(true);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty(StyleTokens::Properties::kVariant,
                            StyleTokens::Properties::kGhost);
        button->setProperty(StyleTokens::Properties::kSizeRole, "previewTool");
        compareLayout->addWidget(button);
    }
    m_viewModeGroup->addButton(m_beforeBtn, 0);
    m_viewModeGroup->addButton(m_afterBtn, 1);
    m_viewModeGroup->addButton(m_splitBtn, 2);
    m_afterBtn->setChecked(true);
    connect(m_viewModeGroup, QOverload<int>::of(&QButtonGroup::idClicked),
            this, &PreviewPanel::onViewModeChanged);
    m_compareControl->setVisible(false);
    inspectionLayout->addWidget(m_compareControl);

    m_maskOverlayBtn = createToolBtn(m_topBar, QCoreApplication::translate("Nebulens", "蒙版"),
                                     QCoreApplication::translate("Nebulens", "显示或隐藏蒙版叠加 (M)"));
    m_maskOverlayBtn->setCheckable(true);
    m_maskOverlayBtn->setVisible(false);
    connect(m_maskOverlayBtn, &QPushButton::clicked,
            this, &PreviewPanel::onToggleMaskOverlay);
    inspectionLayout->addWidget(m_maskOverlayBtn);

    m_infoBtn = createToolBtn(m_topBar, QString(),
                              QCoreApplication::translate("Nebulens", "灰点吸管 (G)"));
    m_infoBtn->setProperty(StyleTokens::Properties::kVariant,
                           StyleTokens::Properties::kIcon);
    m_infoBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::Eyedropper,
        tokenColor(StyleTokens::Colors::kTextSecondary)));
    m_infoBtn->setCheckable(true);
    m_infoBtn->setChecked(false);
    connect(m_infoBtn, &QPushButton::clicked,
            this, &PreviewPanel::onTogglePointSelection);
    inspectionLayout->addWidget(m_infoBtn);

    m_scientificStretchBtn = createToolBtn(
        m_topBar, QCoreApplication::translate("Nebulens", "科学拉伸"),
        QCoreApplication::translate("Nebulens", "自动拉伸处理后图像，仅影响当前显示"));
    m_scientificStretchBtn->setObjectName("previewScientificStretch");
    m_scientificStretchBtn->setCheckable(true);
    m_scientificStretchBtn->hide();
    connect(m_scientificStretchBtn, &QPushButton::clicked,
            this, &PreviewPanel::toggleScientificStretch);
    inspectionLayout->addWidget(m_scientificStretchBtn);
}

void PreviewPanel::setupEmptyState() {
    m_emptyState = new QWidget(m_canvasHost);
    m_emptyState->setObjectName(QStringLiteral("previewEmptyState"));
    m_emptyState->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kCanvas);
    auto* emptyLayout = new QVBoxLayout(m_emptyState);
    emptyLayout->setSpacing(12);
    emptyLayout->setAlignment(Qt::AlignVCenter);
    emptyLayout->setContentsMargins(kPreviewSideInset, 0, kPreviewSideInset, 0);

    m_emptyIcon = new QLabel(m_emptyState);
    m_emptyIcon->hide();

    m_emptyText = new QLabel(QCoreApplication::translate("Nebulens", "拖入一组 RAW 开始"), m_emptyState);
    m_emptyText->setProperty(StyleTokens::Properties::kTextRole,
                             StyleTokens::Properties::kTitle);
    m_emptyText->setAlignment(Qt::AlignCenter);
    m_emptyText->setWordWrap(true);
    emptyLayout->addWidget(m_emptyText);

    m_emptyFormat = new QLabel(
        QCoreApplication::translate("Nebulens", "选择文件，或直接拖入画布"),
        m_emptyState
    );
    m_emptyFormat->setProperty(StyleTokens::Properties::kTextRole,
                               StyleTokens::Properties::kSecondary);
    m_emptyFormat->setAlignment(Qt::AlignCenter);
    m_emptyFormat->setTextFormat(Qt::PlainText);
    m_emptyFormat->setWordWrap(true);
    emptyLayout->addWidget(m_emptyFormat);

    m_emptyImportBtn = new QPushButton(QCoreApplication::translate("Nebulens", "选择文件"), m_emptyState);
    m_emptyImportBtn->setProperty(StyleTokens::Properties::kVariant,
                                  StyleTokens::Properties::kPrimary);
    m_emptyImportBtn->setIcon(
        UiAssets::icon(UiAssets::Glyph::AddPhotos,
                       tokenColor(StyleTokens::Colors::kActionText)));
    m_emptyImportBtn->setIconSize(QSize(16, 16));
    m_emptyImportBtn->setCursor(Qt::PointingHandCursor);
    connect(m_emptyImportBtn, &QPushButton::clicked, this, &PreviewPanel::importRequested);
    emptyLayout->addWidget(m_emptyImportBtn, 0, Qt::AlignCenter);

}

void PreviewPanel::setupImageView() {
    m_scrollArea = new PreviewScrollArea(m_canvasHost);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setAlignment(Qt::AlignCenter);
    m_scrollArea->setProperty(StyleTokens::Properties::kUiRole,
                              StyleTokens::Properties::kCanvas);
    m_scrollArea->setFrameShape(QFrame::NoFrame);

    m_imageContainer = new QWidget();
    m_imageContainer->setAttribute(Qt::WA_StyledBackground);
    m_imageContainer->setProperty(StyleTokens::Properties::kUiRole,
                                  StyleTokens::Properties::kCanvas);
    auto* containerLayout = new QVBoxLayout(m_imageContainer);
    containerLayout->setContentsMargins(kPreviewSideInset, kPreviewVerticalInset,
                                        kPreviewSideInset, kPreviewVerticalInset);
    containerLayout->setAlignment(Qt::AlignCenter);

    m_imageLabel = new ImageLabel(this, m_imageContainer);
    m_imageLabel->setObjectName("previewImageLabel");
    m_imageLabel->setAlignment(Qt::AlignCenter);
    m_imageLabel->setMouseTracking(true);
    m_imageLabel->setFocusPolicy(Qt::StrongFocus);
    m_imageLabel->installEventFilter(this);
    m_scrollArea->viewport()->installEventFilter(this);
    containerLayout->addWidget(m_imageLabel, 0, Qt::AlignCenter);

    m_scrollArea->setWidget(m_imageContainer);
    for (auto* bar : {m_scrollArea->horizontalScrollBar(), m_scrollArea->verticalScrollBar()}) {
        connect(bar, &QScrollBar::actionTriggered, this, [this, bar](int) {
            if (bar->sliderPosition() != bar->value()) m_unreachableInspectionCenter.reset();
        });
        connect(bar, &QScrollBar::sliderMoved, this, [this](int) {
            m_unreachableInspectionCenter.reset();
        });
    }
}

void PreviewPanel::setupBottomBar() {
    m_bottomBar = new QWidget(m_canvasHost);
    m_bottomBar->setObjectName("previewInfoOverlay");
    m_bottomBar->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kOverlay);
    m_bottomBar->setAttribute(Qt::WA_StyledBackground);
    m_bottomBar->setFixedHeight(26);
    m_bottomBar->setVisible(false);

    auto* layout = new QHBoxLayout(m_bottomBar);
    layout->setContentsMargins(8, 0, 8, 0);
    layout->setSpacing(12);

    m_bottomInfo = new QLabel(this);
    m_bottomInfo->setObjectName("previewPixelStatus");
    m_bottomInfo->setTextFormat(Qt::PlainText);
    m_bottomInfo->setProperty(StyleTokens::Properties::kTextRole,
                              StyleTokens::Properties::kCaption);
    layout->addWidget(m_bottomInfo);

    m_bottomFileName = new PreviewFileNameLabel(m_bottomBar);
    m_bottomFileName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_bottomFileName->setTextFormat(Qt::PlainText);
    m_bottomFileName->setProperty(StyleTokens::Properties::kTextRole,
                                  StyleTokens::Properties::kCaption);
    layout->addWidget(m_bottomFileName, 1);

    m_mouseInfo = new QLabel(this);
    m_mouseInfo->setProperty(StyleTokens::Properties::kTextRole,
                             StyleTokens::Properties::kMono);
    layout->addWidget(m_mouseInfo);

    m_maskLegend = new QWidget(m_canvasHost);
    m_maskLegend->setObjectName("previewMaskLegend");
    m_maskLegend->setProperty(StyleTokens::Properties::kUiRole, StyleTokens::Properties::kOverlay);
    m_maskLegend->setAttribute(Qt::WA_StyledBackground);
    auto* legendLayout = new QHBoxLayout(m_maskLegend);
    legendLayout->setContentsMargins(8, 3, 8, 3);
    legendLayout->setSpacing(6);
    const auto addLegendItem = [&](const char* color, const QString& name) {
        auto* swatch = new QWidget(m_maskLegend);
        swatch->setFixedSize(10, 10);
        swatch->setStyleSheet(QStringLiteral("background: %1; border-radius: 2px;")
                                 .arg(tokenColor(color).name()));
        auto* text = new QLabel(name, m_maskLegend);
        text->setProperty(StyleTokens::Properties::kTextRole,
                          StyleTokens::Properties::kCaption);
        legendLayout->addWidget(swatch);
        legendLayout->addWidget(text);
    };
    addLegendItem(StyleTokens::Colors::kMaskSky,
                  QCoreApplication::translate("Nebulens", "天空"));
    legendLayout->addSpacing(4);
    addLegendItem(StyleTokens::Colors::kMaskGround,
                  QCoreApplication::translate("Nebulens", "地景"));
    m_maskLegend->hide();
}

void PreviewPanel::positionCanvasOverlays() {
    if (!m_canvasHost) return;
    const bool compact = m_canvasHost->width() < 520;
    const int inset = compact ? StyleTokens::Spacing::kMicro : StyleTokens::Spacing::kBase;
    const int gap = compact ? 2 : StyleTokens::Spacing::kMicro;
    const int availableWidth = std::max(1, m_canvasHost->width() - 2 * inset);
    const bool showInspectionTools = !m_compareControl->isHidden() ||
        !m_infoBtn->isHidden() || !m_scientificStretchBtn->isHidden() ||
        !m_maskOverlayBtn->isHidden();
    m_inspectionTools->setVisible(showInspectionTools);
    auto* toolsLayout = static_cast<QBoxLayout*>(m_topBar->layout());
    toolsLayout->setSpacing(gap);
    toolsLayout->setContentsMargins(4, compact ? 1 : 2, 4, compact ? 1 : 2);
    const auto toolMargins = toolsLayout->contentsMargins();
    const int singleRowWidth = m_zoomTools->sizeHint().width() +
        m_inspectionTools->sizeHint().width() + toolsLayout->spacing() +
        toolMargins.left() + toolMargins.right();
    toolsLayout->setDirection(showInspectionTools && singleRowWidth > availableWidth
        ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    int top = inset;
    for (auto* widget : {m_topBar, m_maskEditControls}) {
        if (!widget || widget->isHidden()) continue;
        const QSize hint = widget->sizeHint();
        const int width = std::min(availableWidth, hint.width());
        widget->setGeometry((m_canvasHost->width() - width) / 2,
                            top, width, hint.height());
        widget->raise();
        top += hint.height() + gap;
    }
    int bottom = m_canvasHost->height() - inset;
    if (m_bottomBar && !m_bottomBar->isHidden()) {
        m_bottomBar->setFixedHeight(compact ? 22 : 26);
        bottom -= m_bottomBar->height();
        m_bottomBar->setGeometry(inset, bottom, availableWidth, m_bottomBar->height());
        m_bottomBar->raise();
        bottom -= gap;
    }
    const auto placeNote = [this, availableWidth, top, gap, &bottom](QWidget* widget) {
        if (!widget || widget->isHidden()) return;
        const QSize hint = widget->sizeHint();
        int width = std::min(availableWidth, hint.width());
        if (widget == m_resultStateLabel) {
            // A word-wrapped QLabel prefers a short line even on a wide canvas.
            const int minimumHeight = widget->heightForWidth(availableWidth);
            int upper = availableWidth;
            while (width < upper) {
                const int middle = width + (upper - width) / 2;
                if (widget->heightForWidth(middle) <= minimumHeight) upper = middle;
                else width = middle + 1;
            }
        }
        const int preferredHeight = widget->heightForWidth(width);
        const int height = std::max(0, std::min(bottom - top,
            preferredHeight >= 0 ? preferredHeight : hint.height()));
        widget->setGeometry((m_canvasHost->width() - width) / 2,
                            bottom - height, width, height);
        widget->raise();
        bottom -= height + gap;
    };
    placeNote(m_resultStateLabel);
    placeNote(m_resultSummary);
    placeNote(m_maskLegend);
    const QPointF center = inspectionCenter();
    // Reserve viewport space for both rows of controls and the image status.
    if (static_cast<PreviewScrollArea*>(m_scrollArea)->setCanvasInsets(
            top, std::max(0, m_canvasHost->height() - bottom)) &&
        !m_fitToView && !m_currentImage.isNull()) {
        restoreInspectionCenter(center);
    }
}

void PreviewPanel::showImageCanvas() {
    m_emptyState->setVisible(false);
    m_scrollArea->setVisible(true);
    m_topBar->setVisible(true);
    if (m_infoBtn) m_infoBtn->setVisible(m_showingResult && m_infoBtn->isEnabled());
    updateScientificStretchButton();
    updatePreviewStateLabel();
    m_bottomBar->setVisible(m_showInfo);
    positionCanvasOverlays();
}

QString PreviewPanel::sourceContentKey(const QString& filePath) const {
    QFileInfo info(filePath);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

QString PreviewPanel::legacyResultContentKey() const {
    if (m_showingResult &&
        (m_currentContentKey.startsWith(QStringLiteral("result:")) ||
         m_currentContentKey.startsWith(QStringLiteral("quick:")))) {
        return m_currentContentKey;
    }
    return QStringLiteral("result:legacy");
}

void PreviewPanel::saveCurrentViewState() {
    if (m_currentContentKey.isEmpty() || m_currentImage.isNull() ||
        !m_scrollArea) {
        return;
    }
    ViewStateStore::ViewState state;
    state.zoomMode = m_fitToView ? ViewStateStore::ZoomMode::Fit
                                : ViewStateStore::ZoomMode::Manual;
    state.zoom = m_zoom;
    state.horizontalScroll = m_scrollArea->horizontalScrollBar()->value();
    state.verticalScroll = m_scrollArea->verticalScrollBar()->value();
    if (!m_fitToView) state.normalizedCenter = inspectionCenter();
    state.comparisonMode = static_cast<ViewStateStore::ComparisonMode>(
        std::clamp(m_viewMode, 0, 2));
    state.splitPosition = m_splitPosition;
    state.maskOverlayVisible = m_maskOverlayVisible;
    m_viewStateStore.save(m_currentContentKey, state);
}

bool PreviewPanel::beginContentSwitch(const QString& contentKey) {
    const QString key = contentKey.trimmed();
    const bool sameContent = !key.isEmpty() && key == m_currentContentKey;
    saveCurrentViewState();
    m_unreachableInspectionCenter.reset();
    stopZoomAnimation();
    clearFullResolutionSource();
    m_resultLabel.clear();
    ++m_viewRestoreGeneration;
    m_currentContentKey = key;
    m_pendingViewState = key.isEmpty()
        ? std::optional<ViewStateStore::ViewState>()
        : m_viewStateStore.stateFor(key);
    return sameContent;
}

void PreviewPanel::finishContentSwitch() {
    if (m_currentImage.isNull()) return;
    showImageCanvas();
    onFitView();
    const uint64_t generation = m_viewRestoreGeneration;
    const QString key = m_currentContentKey;
    const auto pending = m_pendingViewState;
    m_pendingViewState.reset();
    QTimer::singleShot(0, this, [this, generation, key, pending]() {
        if (generation != m_viewRestoreGeneration ||
            key != m_currentContentKey || m_currentImage.isNull()) {
            return;
        }
        if (pending) {
            restoreViewState(*pending);
        } else if (m_fitToView) {
            applyFitZoom();
        }
        updateZoomDisplay();
    });
}

void PreviewPanel::restoreViewState(const ViewStateStore::ViewState& state) {
    m_viewMode = hasComparison()
        ? std::clamp(static_cast<int>(state.comparisonMode), 0, 2)
        : 1;
    m_beforeAfterMode = m_viewMode == 2;
    m_splitPosition = state.splitPosition;
    updateComparisonButtons();
    emit beforeAfterModeChanged(m_beforeAfterMode);
    setMaskOverlayVisible(state.maskOverlayVisible && hasMaskData());

    if (state.zoomMode == ViewStateStore::ZoomMode::Fit) {
        m_fitToView = true;
        applyFitZoom();
        return;
    }

    m_fitToView = false;
    m_zoom = std::clamp(state.zoom, 0.01, maximumSafeZoom());
    m_zoom100Btn->setChecked(qFuzzyCompare(m_zoom, 1.0));
    applyZoom();
    if (state.normalizedCenter) {
        restoreInspectionCenter(*state.normalizedCenter);
    } else {
        m_imageContainer->layout()->activate();
        m_scrollArea->horizontalScrollBar()->setValue(state.horizontalScroll);
        m_scrollArea->verticalScrollBar()->setValue(state.verticalScroll);
    }
    updateZoomDisplay();
    emit zoomChanged(m_zoom);
}

void PreviewPanel::updateComparisonButtons() {
    if (m_beforeBtn) {
        const QSignalBlocker blocker(m_beforeBtn);
        m_beforeBtn->setChecked(m_viewMode == 0);
    }
    if (m_afterBtn) {
        const QSignalBlocker blocker(m_afterBtn);
        m_afterBtn->setChecked(m_viewMode == 1);
    }
    if (m_splitBtn) {
        const QSignalBlocker blocker(m_splitBtn);
        m_splitBtn->setChecked(m_viewMode == 2);
    }
    setButtonVariant(m_beforeBtn, m_viewMode == 0
        ? StyleTokens::Properties::kSecondaryButton
        : StyleTokens::Properties::kGhost);
    setButtonVariant(m_afterBtn, m_viewMode == 1
        ? StyleTokens::Properties::kSecondaryButton
        : StyleTokens::Properties::kGhost);
    setButtonVariant(m_splitBtn, m_viewMode == 2
        ? StyleTokens::Properties::kSecondaryButton
        : StyleTokens::Properties::kGhost);
}

void PreviewPanel::setMaskOverlayVisible(bool visible) {
    m_maskOverlayVisible = visible && hasMaskData();
    const bool legendChanged = m_maskLegend->isHidden() == m_maskOverlayVisible;
    m_maskLegend->setVisible(m_maskOverlayVisible);
    if (m_maskOverlayBtn) {
        const QSignalBlocker blocker(m_maskOverlayBtn);
        m_maskOverlayBtn->setChecked(m_maskOverlayVisible);
        setButtonVariant(m_maskOverlayBtn, m_maskOverlayVisible
            ? StyleTokens::Properties::kSecondaryButton
            : StyleTokens::Properties::kGhost);
    }
    if (!m_currentImage.isNull()) updateImageDisplay();
    if (legendChanged) positionCanvasOverlays();
}

QPointF PreviewPanel::viewportCenter() const {
    if (!m_scrollArea || !m_scrollArea->viewport()) return {};
    return QPointF(m_scrollArea->viewport()->rect().center());
}

QPointF PreviewPanel::normalizedImagePoint(const QPointF& viewportPoint) const {
    if (m_renderedImageSize.isEmpty()) return QPointF(0.5, 0.5);
    const QPointF point = m_imageLabel->mapFrom(m_scrollArea->viewport(), viewportPoint);
    return QPointF(std::clamp(point.x() / m_renderedImageSize.width(), 0.0, 1.0),
                   std::clamp(point.y() / m_renderedImageSize.height(), 0.0, 1.0));
}

QPointF PreviewPanel::inspectionCenter() const {
    return m_unreachableInspectionCenter.value_or(normalizedImagePoint(viewportCenter()));
}

void PreviewPanel::restoreInspectionCenter(const QPointF& center) {
    // Keep the source point through scrollbar layout and proxy scroll limits.
    // Explicit pan and zoom interactions replace it with the user's new focus.
    const QPointF target = center;
    anchorImagePoint(target, viewportCenter());
    m_unreachableInspectionCenter = target;
}

void PreviewPanel::anchorImagePoint(const QPointF& normalized, const QPointF& viewportPoint) {
    // A reduced minimum size leaves the old scroll widget geometry in place
    // until Qt processes its layout request. Settle that geometry before mapping.
    m_imageContainer->resize(
        m_imageContainer->minimumSize().expandedTo(m_scrollArea->viewport()->size()));
    m_imageContainer->layout()->activate();
    const QPoint newTopLeft = m_imageLabel->mapTo(m_scrollArea->viewport(), QPoint());
    const QPointF newPoint(
        newTopLeft.x() + normalized.x() * m_renderedImageSize.width(),
        newTopLeft.y() + normalized.y() * m_renderedImageSize.height());
    const QPointF delta = newPoint - viewportPoint;
    m_scrollArea->horizontalScrollBar()->setValue(
        m_scrollArea->horizontalScrollBar()->value() + qRound(delta.x()));
    m_scrollArea->verticalScrollBar()->setValue(
        m_scrollArea->verticalScrollBar()->value() + qRound(delta.y()));
}

void PreviewPanel::setZoomAnchored(double zoom,
                                   const QPointF& viewportAnchor) {
    if (m_currentImage.isNull()) return;
    m_unreachableInspectionCenter.reset();
    const QPointF normalized = normalizedImagePoint(viewportAnchor);
    m_fitToView = false;
    m_zoom = std::clamp(zoom, 0.01, maximumSafeZoom());
    applyZoom();
    anchorImagePoint(normalized, viewportAnchor);
    updateZoomDisplay();
    emit zoomChanged(m_zoom);
}

void PreviewPanel::stopZoomAnimation() {
    if (!m_zoomAnimation) return;
    m_zoomAnimation->stop();
    m_zoomAnimation->deleteLater();
    m_zoomAnimation = nullptr;
}

void PreviewPanel::animateZoomTo(double zoom,
                                 const QPointF& viewportAnchor) {
    const double visibleZoom = inspectingOriginalPixels()
        ? m_renderedImageSize.width() / displayedImage().width() : m_zoom;
    const double requested = zoom * (visibleZoom / m_zoom);
    const double target = std::clamp(requested, 0.01, maximumSafeZoom());
    if (qFuzzyCompare(visibleZoom, target) ||
        (requested > visibleZoom && target < visibleZoom)) return;
    stopZoomAnimation();
    auto* animation = new QVariantAnimation(this);
    m_zoomAnimation = animation;
    animation->setStartValue(visibleZoom);
    animation->setEndValue(target);
    animation->setDuration(StyleTokens::Motion::kBaseMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation, &QVariantAnimation::valueChanged, this,
            [this, viewportAnchor](const QVariant& value) {
                m_zoom100Btn->setChecked(false);
                setZoomAnchored(value.toDouble(), viewportAnchor);
            });
    connect(animation, &QVariantAnimation::finished, this,
            [this, animation]() {
                if (m_zoomAnimation == animation) m_zoomAnimation = nullptr;
                animation->deleteLater();
            });
    animation->start();
}

void PreviewPanel::loadImage(const QString& filePath) {
    if (filePath.isEmpty()) {
        clearImage();
        return;
    }

    QFileInfo info(filePath);
    beginContentSwitch(sourceContentKey(filePath));
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
    setPointSelectionActive(false);
    clearSelectedPoint();
    clearMaskOverlay();
    const uint64_t generation = ++m_previewGeneration;
    m_previewPool.clear();
    m_currentFilePath = filePath;
    m_imageFileName = info.fileName();
    m_currentImage = QImage();
    m_showingResult = false;
    resetComparison();
    m_imageLabel->setPixmap(QPixmap());
    m_scrollArea->setVisible(false);
    m_emptyState->setVisible(true);
    m_topBar->setVisible(false);
    m_resultStateLabel->hide();
    m_resultSummary->hide();
    m_bottomBar->setVisible(false);
    m_emptyText->setText(QCoreApplication::translate("Nebulens", "正在生成 RAW 预览..."));
    m_emptyFormat->setText(info.fileName());
    m_emptyImportBtn->setVisible(false);
    m_bottomInfo->setText(QCoreApplication::translate("Nebulens", "正在加载 %1").arg(info.fileName()));

    QPointer<PreviewPanel> safePanel(this);
    m_previewPool.start([safePanel, filePath, generation]() {
        RawImageLoader loader;
        RawImageLoader::PreviewData preview;
        RawImageLoader::Metadata metadata;
        constexpr int kPreviewLongSide = 2400;
        const bool loaded = loader.loadPreview(
            filePath, kPreviewLongSide, preview, &metadata);

        QImage image;
        if (loaded && preview.encoding == RawImageLoader::PreviewData::Encoding::Jpeg) {
            image = QImage::fromData(preview.bytes.data(),
                                     static_cast<int>(preview.bytes.size()), "JPEG");
        } else if (loaded && preview.width > 0 && preview.height > 0) {
            const QImage borrowed(preview.bytes.data(), preview.width,
                                  preview.height, preview.width * 3,
                                  QImage::Format_RGB888);
            image = borrowed.copy();
        }
        if (!image.isNull() &&
            std::max(image.width(), image.height()) > kPreviewLongSide) {
            image = image.scaled(kPreviewLongSide, kPreviewLongSide,
                                 Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation);
        }

        if (!safePanel) return;
        QMetaObject::invokeMethod(safePanel.data(),
            [safePanel, filePath, generation, image, metadata]() {
                if (!safePanel ||
                    safePanel->m_previewGeneration.load() != generation) {
                    return;
                }
                safePanel->m_emptyImportBtn->setVisible(true);
                if (image.isNull()) {
                    safePanel->m_emptyText->setText(
                        QCoreApplication::translate("Nebulens", "无法生成这张照片的预览"));
                    safePanel->m_emptyFormat->setText(
                        QCoreApplication::translate("Nebulens", "可选择其他素材，正式处理不会使用浏览预览"));
                    safePanel->m_bottomInfo->setText(
                        QCoreApplication::translate("Nebulens", "预览加载失败 | %1")
                            .arg(QFileInfo(filePath).fileName()));
                    emit safePanel->sourcePreviewFailed(filePath);
                    return;
                }

                safePanel->m_currentImage = image;
                safePanel->m_imageIso = metadata.iso;
                safePanel->m_imageExposure = metadata.exposureTime;
                safePanel->m_imageFocalLength = metadata.focalLength;
                safePanel->finishContentSwitch();
                emit safePanel->sourcePreviewReady(
                    filePath, image, metadata.iso, metadata.exposureTime,
                    metadata.aperture, metadata.focalLength);
            }, Qt::QueuedConnection);
    });
}

void PreviewPanel::loadImage(const QImage& image) {
    loadImage(image, QStringLiteral("image:%1")
                         .arg(++m_anonymousContentGeneration));
}

void PreviewPanel::loadImage(const QImage& image,
                             const QString& contentKey) {
    ++m_previewGeneration;
    m_previewPool.clear();
    if (image.isNull()) {
        clearImage();
        return;
    }
    const bool sameContent = beginContentSwitch(contentKey);
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
    if (!sameContent) {
        setPointSelectionActive(false);
        clearSelectedPoint();
        clearMaskOverlay();
    }
    m_currentImage = image;
    m_currentFilePath.clear();
    m_imageFileName = isShowingHistoryResult()
        ? QFileInfo(m_currentContentKey.mid(QStringLiteral("history:").size())).fileName()
        : QString();
    m_imageExposure = m_imageIso = m_imageFocalLength = 0;
    m_showingResult = false;
    resetComparison();

    finishContentSwitch();
}

void PreviewPanel::loadReadOnlyResultPreview(const QImage& image,
                                             const QString& contentKey,
                                             const QString& label) {
    loadImage(image, contentKey);
    if (image.isNull()) return;
    m_showingResult = true;
    showImageCanvas();
    setResultLabel(label);
}

void PreviewPanel::load16BitImage(const std::vector<uint16_t>& data, int w, int h) {
    load16BitImage(data, w, h, legacyResultContentKey());
}

void PreviewPanel::load16BitImage(const std::vector<uint16_t>& data, int w,
                                  int h, const QString& contentKey) {
    ++m_previewGeneration;
    m_previewPool.clear();
    const QImage image = srgbImage(PreviewToneMapper::mapSrgbMono16(data, w, h));
    if (image.isNull()) {
        clearImage();
        return;
    }
    const bool sameContent = beginContentSwitch(contentKey);
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
    if (!sameContent) {
        setPointSelectionActive(false);
        clearSelectedPoint();
        clearMaskOverlay();
    }

    m_currentImage = image;
    m_showingResult = true;
    resetComparison();
    m_currentFilePath.clear();
    m_imageFileName = QCoreApplication::translate("Nebulens", "堆栈结果");
    m_imageIso = 0;
    m_imageExposure = 0.0;
    m_imageFocalLength = 0;

    finishContentSwitch();
}

void PreviewPanel::loadRgb16BitImage(const std::vector<uint16_t>& rgb, int w, int h) {
    loadRgb16BitImage(rgb, w, h, legacyResultContentKey());
}

void PreviewPanel::setFullResolutionSource(
    std::shared_ptr<const std::vector<uint16_t>> rgb, int w, int h) {
    if (rgb && w > 0 && h > 0) {
        m_pendingFullResolution = std::move(rgb);
        m_pendingFullResolutionSize = QSize(w, h);
        return;
    }
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
    if (!m_fullResolution) return;
    const QPointF center = inspectionCenter();
    clearFullResolutionSource();
    updateScientificStretchButton();
    applyZoom();
    restoreInspectionCenter(center);
    updateZoomDisplay();
    positionCanvasOverlays();
}

void PreviewPanel::clearFullResolutionSource() {
    m_fullResolution.reset();
    m_fullResolutionSize = {};
    clearScientificStretch();
}

void PreviewPanel::attachFullResolutionSource(
    const std::vector<uint16_t>& data, QSize size) {
    if (m_pendingFullResolution.get() == &data && m_pendingFullResolutionSize == size) {
        m_fullResolution = std::move(m_pendingFullResolution);
        m_fullResolutionSize = size;
    }
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
}

void PreviewPanel::loadRgb16BitImage(const std::vector<uint16_t>& rgb, int w,
                                     int h, const QString& contentKey) {
    ++m_previewGeneration;
    m_previewPool.clear();
    const QImage image = srgbImage(PreviewToneMapper::mapSrgb16(rgb, w, h));
    if (image.isNull()) {
        clearImage();
        return;
    }
    const bool sameContent = beginContentSwitch(contentKey);
    if (!sameContent) {
        setPointSelectionActive(false);
        clearSelectedPoint();
        clearMaskOverlay();
    }

    attachFullResolutionSource(rgb, QSize(w, h));
    m_currentImage = image;
    m_showingResult = true;
    resetComparison();
    m_currentFilePath.clear();
    m_imageFileName = QCoreApplication::translate("Nebulens", "堆栈结果");
    m_imageIso = 0;
    m_imageExposure = 0.0;
    m_imageFocalLength = 0;

    finishContentSwitch();
}

void PreviewPanel::loadRgb16BitComparison(const QImage& before,
                                           const std::vector<uint16_t>& afterRgb,
                                           int w, int h,
                                           uint16_t blackPoint,
                                           uint16_t whitePoint) {
    loadRgb16BitComparison(before, afterRgb, w, h, blackPoint, whitePoint,
                           legacyResultContentKey());
}

void PreviewPanel::loadRgb16BitComparison(
    const QImage& before, const std::vector<uint16_t>& afterRgb,
    int w, int h, uint16_t, uint16_t,
    const QString& contentKey) {
    ++m_previewGeneration;
    m_previewPool.clear();
    const QImage after = srgbImage(PreviewToneMapper::mapSrgb16(afterRgb, w, h));
    if (after.isNull()) {
        clearImage();
        return;
    }
    const bool sameContent = beginContentSwitch(contentKey);
    if (!sameContent) {
        setPointSelectionActive(false);
        clearSelectedPoint();
        clearMaskOverlay();
    }

    attachFullResolutionSource(afterRgb, QSize(w, h));
    m_currentImage = after;
    m_showingResult = true;
    m_currentFilePath.clear();
    m_imageFileName = QCoreApplication::translate("Nebulens", "处理结果");
    m_imageIso = 0;
    m_imageExposure = 0.0;
    m_imageFocalLength = 0;

    if (!before.isNull()) {
        setComparisonImages(
            before.size() == after.size()
                ? before
                : before.scaled(after.size(), Qt::IgnoreAspectRatio,
                                Qt::SmoothTransformation),
            after);
    } else {
        resetComparison();
    }

    finishContentSwitch();
}

void PreviewPanel::clearImage() {
    saveCurrentViewState();
    m_unreachableInspectionCenter.reset();
    stopZoomAnimation();
    clearFullResolutionSource();
    m_pendingFullResolution.reset();
    m_pendingFullResolutionSize = {};
    m_renderedImageSize = {};
    ++m_viewRestoreGeneration;
    m_pendingViewState.reset();
    m_currentContentKey.clear();
    setPointSelectionActive(false);
    m_selectedPointX = -1.0;
    m_selectedPointY = -1.0;
    ++m_previewGeneration;
    m_previewPool.clear();
    m_currentImage = QImage();
    clearMaskOverlay();
    m_resultLabel.clear();
    m_beforeImage = QImage();
    m_afterImage = QImage();
    invalidateComparisonRenderCache();
    m_currentFilePath.clear();
    m_imageFileName.clear();
    m_imageIso = 0;
    m_imageExposure = 0.0;
    m_imageFocalLength = 0;
    m_zoom = 1.0;
    m_fitToView = true;
    m_showingResult = false;
    m_viewMode = 1;
    m_beforeAfterMode = false;
    if (m_compareControl) m_compareControl->setVisible(false);
    if (m_afterBtn) m_afterBtn->setChecked(true);
    emit comparisonAvailabilityChanged(false);

    m_imageLabel->setPixmap(QPixmap());
    m_emptyState->setVisible(true);
    m_emptyText->setText(QCoreApplication::translate("Nebulens", "拖入一组 RAW 开始"));
    m_emptyFormat->setText(QCoreApplication::translate("Nebulens", "选择文件，或直接拖入画布"));
    m_emptyImportBtn->setVisible(true);
    m_scrollArea->setVisible(false);
    m_topBar->setVisible(false);
    updatePreviewStateLabel();
    m_resultSummary->hide();
    m_maskEditControls->setVisible(false);
    m_maskLegend->hide();
    m_bottomBar->setVisible(false);
    m_bottomInfo->clear();
    m_bottomFileName->clear();
    m_mouseInfo->clear();
}

void PreviewPanel::setZoom(double zoom) {
    stopZoomAnimation();
    m_zoom100Btn->setChecked(qFuzzyCompare(zoom, 1.0));
    setZoomAnchored(zoom, viewportCenter());
}

double PreviewPanel::zoom() const {
    return m_zoom;
}

void PreviewPanel::setInfo(const QString& info) {
    m_bottomInfo->setText(info);
}

void PreviewPanel::setResultLabel(const QString& label) {
    if (!m_showingResult) return;
    m_imageFileName = label.isEmpty()
        ? QCoreApplication::translate("Nebulens", "处理结果") : label;
    m_resultLabel = label;
    if (updatePreviewStateLabel()) positionCanvasOverlays();
    updateZoomDisplay();
}

bool PreviewPanel::updatePreviewStateLabel() {
    const QString label = m_showingResult ? m_resultLabel : QString();
    const bool textChanged = m_resultStateLabel->text() != label;
    const bool visibilityChanged = m_resultStateLabel->isHidden() != label.isEmpty();
    if (textChanged) {
        m_resultStateLabel->setText(label);
        m_resultStateLabel->setToolTip(label.toHtmlEscaped());
    }
    if (visibilityChanged) m_resultStateLabel->setVisible(!label.isEmpty());
    return textChanged || visibilityChanged;
}

void PreviewPanel::setSamplingAvailable(bool available) {
    if (!m_infoBtn || m_infoBtn->isEnabled() == available) return;
    if (!available && m_pointSelectionActive) setPointSelectionActive(false);
    m_infoBtn->setEnabled(available);
    m_infoBtn->setVisible(available && m_showingResult);
    positionCanvasOverlays();
}

void PreviewPanel::setPointSelectionActive(bool active) {
    m_pointSelectionActive = active && !m_currentImage.isNull();
    if (!m_imageLabel) return;
    if (m_pointSelectionActive && hasComparison()) {
        onViewModeChanged(0);
    }
    if (m_infoBtn) {
        const QSignalBlocker blocker(m_infoBtn);
        m_infoBtn->setChecked(m_pointSelectionActive);
        setButtonVariant(m_infoBtn, m_pointSelectionActive
            ? StyleTokens::Properties::kSecondaryButton
            : StyleTokens::Properties::kIcon);
    }
    updateImageCursor();
    if (m_pointSelectionActive && m_mouseInfo) {
        m_mouseInfo->setText(QCoreApplication::translate("Nebulens", "点击应为灰色的天空区域"));
    }
}

void PreviewPanel::setSelectedPoint(double normalizedX,
                                    double normalizedY) {
    if (!std::isfinite(normalizedX) || !std::isfinite(normalizedY)) return;
    m_selectedPointX = std::clamp(normalizedX, 0.0, 1.0);
    m_selectedPointY = std::clamp(normalizedY, 0.0, 1.0);
    applyZoom();
}

void PreviewPanel::clearSelectedPoint() {
    if (m_selectedPointX < 0.0 && m_selectedPointY < 0.0) return;
    m_selectedPointX = -1.0;
    m_selectedPointY = -1.0;
    if (!m_currentImage.isNull()) applyZoom();
}

void PreviewPanel::onFitView() {
    if (m_currentImage.isNull()) return;

    stopZoomAnimation();
    m_unreachableInspectionCenter.reset();
    m_zoom100Btn->setChecked(false);
    m_fitToView = true;
    applyFitZoom();
}

void PreviewPanel::applyFitZoom() {
    if (m_currentImage.isNull()) return;

    const double fitZoom = fitZoomForViewport();
    if (fitZoom <= 0.0) return;

    m_zoom = std::clamp(fitZoom, 0.01, maximumSafeZoom());

    applyZoom();
    updateZoomDisplay();
    emit zoomChanged(m_zoom);
}

double PreviewPanel::fitZoomForViewport() const {
    if (!m_scrollArea || !m_scrollArea->viewport()) return 0.0;
    const QImage& image = displayedImage();
    if (image.isNull()) return 0.0;

    const int viewW = m_scrollArea->viewport()->width() - 2 * kPreviewSideInset;
    const int viewH = m_scrollArea->viewport()->height() - 2 * kPreviewVerticalInset;
    if (viewW <= 0 || viewH <= 0) return 0.0;

    const double scaleW = static_cast<double>(viewW) / image.width();
    const double scaleH = static_cast<double>(viewH) / image.height();
    return std::min(scaleW, scaleH);
}

void PreviewPanel::onZoom100() {
    setZoom(1.0);
}

void PreviewPanel::onZoomIn() {
    animateZoomTo(m_zoom * 1.25, viewportCenter());
}

void PreviewPanel::onZoomOut() {
    animateZoomTo(m_zoom * 0.8, viewportCenter());
}

void PreviewPanel::onToggleBeforeAfter() {
    onViewModeChanged(2);
}

void PreviewPanel::onViewModeChanged(int id) {
    if (!hasComparison()) return;
    const QPointF center = inspectionCenter();
    m_viewMode = std::clamp(id, 0, 2);
    if (m_viewMode != 1) clearScientificStretch();
    m_beforeAfterMode = m_viewMode == 2;
    updateComparisonButtons();
    emit beforeAfterModeChanged(m_beforeAfterMode);
    if (m_fitToView) {
        applyFitZoom();
    } else {
        applyZoom();
        restoreInspectionCenter(center);
        updateZoomDisplay();
    }
}

void PreviewPanel::toggleScientificStretch(bool enabled) {
    if (enabled && m_fullResolution) {
        try {
            const int w = m_fullResolutionSize.width();
            const int h = m_fullResolutionSize.height();
            const auto [black, white] = PreviewToneMapper::rgbStretchRange(
                *m_fullResolution, w, h);
            m_scientificStretch = std::make_unique<PreviewToneMapper::TransferTable>(
                PreviewToneMapper::scientificStretchTable(black, white));
            m_scientificImage = srgbImage(PreviewToneMapper::mapRgb16WithTransfer(
                *m_fullResolution, w, h, *m_scientificStretch));
        } catch (const std::bad_alloc&) {
            m_scientificImage = {};
        }
        if (m_scientificImage.isNull()) {
            clearScientificStretch();
            showResultSummary(QCoreApplication::translate("Nebulens", "无法生成科学拉伸预览"));
        }
    } else {
        clearScientificStretch();
    }

    updateScientificStretchButton();
    if (m_scientificStretch && m_viewMode != 1) {
        onViewModeChanged(1);
    } else {
        updateImageDisplay();
        updateZoomDisplay();
    }
}

void PreviewPanel::clearScientificStretch() {
    if (!m_scientificStretch && !m_scientificStretchBtn->isChecked()) return;
    m_scientificStretch.reset();
    m_scientificImage = {};
    updateScientificStretchButton();
}

void PreviewPanel::updateScientificStretchButton() {
    const QSignalBlocker blocker(m_scientificStretchBtn);
    m_scientificStretchBtn->setVisible(m_fullResolution != nullptr);
    m_scientificStretchBtn->setChecked(m_scientificStretch != nullptr);
    setButtonVariant(m_scientificStretchBtn, m_scientificStretch
        ? StyleTokens::Properties::kSecondaryButton
        : StyleTokens::Properties::kGhost);
}

const PreviewToneMapper::TransferTable& PreviewPanel::displayTransfer() const {
    return m_scientificStretch ? *m_scientificStretch
                               : PreviewToneMapper::linearToSrgb8Table();
}

void PreviewPanel::onToggleInfo() {
    m_showInfo = m_infoBtn->isChecked();
    m_bottomBar->setVisible(m_showInfo);
    positionCanvasOverlays();
}

void PreviewPanel::onToggleMaskOverlay() {
    setMaskOverlayVisible(m_maskOverlayBtn && m_maskOverlayBtn->isChecked());
}

void PreviewPanel::onTogglePointSelection() {
    setPointSelectionActive(m_infoBtn && m_infoBtn->isChecked());
}

void PreviewPanel::updateImageCursor() {
    if (!m_imageLabel) return;
    if (m_pointSelectionActive || m_maskEditingActive) {
        m_imageLabel->setCursor(Qt::CrossCursor);
    } else if (m_panning) {
        m_imageLabel->setCursor(Qt::ClosedHandCursor);
    } else {
        m_imageLabel->setCursor(Qt::OpenHandCursor);
    }
}

void PreviewPanel::updateImageDisplay() {
    if (m_currentImage.isNull()) return;
    applyZoom();
}

bool PreviewPanel::inspectingOriginalPixels() const {
    return m_fullResolution && m_viewMode == 1 &&
        !m_fitToView && m_zoom100Btn->isChecked();
}

QPoint PreviewPanel::sourcePixelAt(const QPointF& labelPosition) const {
    const qreal dpr = m_imageLabel->devicePixelRatioF();
    const QPointF position = m_imageLabel->mapTo(window(), QPointF()) * dpr;
    const QPointF sample = labelPosition * dpr + (position - devicePixelOrigin(position));
    const QPoint pixel(qFloor(sample.x()), qFloor(sample.y()));
    if (QRect(QPoint(), m_fullResolutionSize).contains(pixel)) return pixel;
    return QPoint(-1, -1);
}

void PreviewPanel::paintOriginalPixels(QPainter& painter, const QRect& exposed) const {
    const qreal dpr = m_imageLabel->devicePixelRatioF();
    const QPointF origin = painter.deviceTransform().map(QPointF());
    const QPointF shift = (devicePixelOrigin(origin) - origin) / dpr;
    const QRectF region = QRectF(exposed).translated(-shift);
    painter.translate(shift);
    const int width = m_fullResolutionSize.width();
    const int height = m_fullResolutionSize.height();
    const int left = std::max(0, qFloor(region.left() * dpr));
    const int top = std::max(0, qFloor(region.top() * dpr));
    const int right = std::min(width, qCeil(region.right() * dpr));
    const int bottom = std::min(height, qCeil(region.bottom() * dpr));
    const auto& data = *m_fullResolution;
    const auto& lookup = displayTransfer();
    // The scroll area represents the whole image, while each paint converts
    // only the exposed source pixels and holds at most one 512×512 tile.
    constexpr int tileSize = 512;
    for (int y = top; y < bottom; y += tileSize) {
        for (int x = left; x < right; x += tileSize) {
            QImage tile(std::min(tileSize, right - x), std::min(tileSize, bottom - y),
                        QImage::Format_RGB32);
            if (tile.isNull()) return;
            tile.setColorSpace(QColorSpace::SRgb);
            tile.setDevicePixelRatio(dpr);
            for (int row = 0; row < tile.height(); ++row) {
                auto* output = reinterpret_cast<QRgb*>(tile.scanLine(row));
                const auto* input = data.data() +
                    (static_cast<size_t>(y + row) * width + x) * 3;
                for (int column = 0; column < tile.width(); ++column, input += 3) {
                    output[column] = qRgb(lookup[input[0]], lookup[input[1]], lookup[input[2]]);
                }
            }
            painter.drawImage(QPointF(x / dpr, y / dpr), tile);
        }
    }

    if (m_maskOverlayVisible) {
        const QRectF overlayRegion = region.intersected(
            QRectF(QPointF(), m_renderedImageSize));
        const auto drawOverlay = [&](const QImage& image, bool smooth) {
            if (image.isNull() || overlayRegion.isEmpty()) return;
            const double sx = image.width() / m_renderedImageSize.width();
            const double sy = image.height() / m_renderedImageSize.height();
            painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
            painter.drawImage(overlayRegion, image,
                QRectF(overlayRegion.x() * sx, overlayRegion.y() * sy,
                       overlayRegion.width() * sx, overlayRegion.height() * sy));
        };
        drawOverlay(m_maskOverlay, true);
        drawOverlay(m_groundHintOverlay, false);
    }
    drawSelectedPoint(painter);
}

void PreviewPanel::drawSelectedPoint(QPainter& painter) const {
    if (m_selectedPointX < 0.0 || m_selectedPointY < 0.0) return;
    const QPointF center(m_selectedPointX * m_renderedImageSize.width(),
                         m_selectedPointY * m_renderedImageSize.height());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(tokenColor(StyleTokens::Colors::kPhotoBadge), 4.0));
    painter.drawEllipse(center, 8.0, 8.0);
    painter.setPen(QPen(tokenColor(StyleTokens::Colors::kPhotoInk), 2.0));
    painter.drawEllipse(center, 8.0, 8.0);
    painter.drawLine(center + QPointF(-12.0, 0.0), center + QPointF(-5.0, 0.0));
    painter.drawLine(center + QPointF(5.0, 0.0), center + QPointF(12.0, 0.0));
    painter.drawLine(center + QPointF(0.0, -12.0), center + QPointF(0.0, -5.0));
    painter.drawLine(center + QPointF(0.0, 5.0), center + QPointF(0.0, 12.0));
}

void PreviewPanel::applyZoom() {
    const QImage& image = displayedImage();
    if (image.isNull()) return;

    if (inspectingOriginalPixels()) {
        if (!m_imageLabel->pixmap().isNull()) m_imageLabel->clear();
        const qreal dpr = m_imageLabel->devicePixelRatioF();
        m_renderedImageSize = QSizeF(m_fullResolutionSize) / dpr;
        const QSize size(qCeil(m_renderedImageSize.width()), qCeil(m_renderedImageSize.height()));
        m_imageLabel->setFixedSize(size);
        m_imageContainer->setMinimumSize(size + QSize(2 * kPreviewSideInset,
                                                      2 * kPreviewVerticalInset));
        m_imageLabel->update();
        return;
    }

    const int w = std::max(1, qRound(image.width() * m_zoom));
    const int h = std::max(1, qRound(image.height() * m_zoom));

    QPixmap pixmap;
    if (m_viewMode == 2 && hasComparison()) {
        const QSize renderSize(w, h);
        if (m_scaledComparisonSize != renderSize ||
            m_scaledBeforeCache.isNull() || m_scaledAfterCache.isNull()) {
            m_scaledBeforeCache = QPixmap::fromImage(m_beforeImage).scaled(
                renderSize, Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
            m_scaledAfterCache = QPixmap::fromImage(m_afterImage).scaled(
                renderSize, Qt::IgnoreAspectRatio,
                Qt::SmoothTransformation);
            m_splitComposite = QPixmap(renderSize);
            m_scaledComparisonSize = renderSize;
        }
        const int splitX = std::clamp(
            qRound(m_splitPosition * w), 1, std::max(1, w - 1));
        // Release QLabel's implicit share before painting so repeated divider
        // drags reuse the same composite allocation instead of detaching a new
        // full-size pixmap on every mouse move.
        m_imageLabel->clear();
        QPainter comparisonPainter(&m_splitComposite);
        comparisonPainter.drawPixmap(0, 0, m_scaledAfterCache);
        comparisonPainter.setClipRect(QRect(0, 0, splitX, h));
        comparisonPainter.drawPixmap(0, 0, m_scaledBeforeCache);
        comparisonPainter.setClipping(false);
        const QColor light = tokenColor(StyleTokens::Colors::kPhotoInk);
        QColor shadow = tokenColor(StyleTokens::Colors::kPhotoBadge);
        shadow.setAlpha(220);
        comparisonPainter.setPen(QPen(shadow, 3));
        comparisonPainter.drawLine(splitX, 0, splitX, h);
        comparisonPainter.setPen(QPen(light, 1));
        comparisonPainter.drawLine(splitX, 0, splitX, h);
        if (w > 120 && h > 80) {
            comparisonPainter.setPen(QPen(shadow, 4));
            comparisonPainter.drawEllipse(
                QPointF(splitX, h / 2.0), 9.0, 15.0);
            comparisonPainter.setPen(QPen(light, 1.5));
            comparisonPainter.setBrush(shadow);
            comparisonPainter.drawEllipse(
                QPointF(splitX, h / 2.0), 9.0, 15.0);
            comparisonPainter.drawLine(splitX - 3, h / 2 - 5,
                                       splitX - 3, h / 2 + 5);
            comparisonPainter.drawLine(splitX + 3, h / 2 - 5,
                                       splitX + 3, h / 2 + 5);
        }
        if (w > 180 && h > 48) {
            const QString before = QCoreApplication::translate("Nebulens", "处理前");
            const QString after = QCoreApplication::translate("Nebulens", "处理后");
            const QFontMetrics metrics = comparisonPainter.fontMetrics();
            const int labelHeight = metrics.height() + 6;
            const auto drawBadge = [&](const QRect& area, const QString& text) {
                comparisonPainter.setPen(Qt::NoPen);
                comparisonPainter.setBrush(shadow);
                comparisonPainter.drawRoundedRect(area, 4, 4);
                comparisonPainter.setPen(light);
                comparisonPainter.drawText(area, Qt::AlignCenter, text);
            };
            const int beforeWidth = metrics.horizontalAdvance(before) + 14;
            const int afterWidth = metrics.horizontalAdvance(after) + 14;
            if (splitX >= beforeWidth + 12) drawBadge(QRect(8, 8, beforeWidth, labelHeight), before);
            if (w - splitX >= afterWidth + 12) {
                drawBadge(QRect(w - afterWidth - 8, 8, afterWidth, labelHeight), after);
            }
        }
        comparisonPainter.end();
        pixmap = m_splitComposite;
    } else {
        pixmap = QPixmap::fromImage(image);
        if (w != image.width() || h != image.height()) {
            pixmap = pixmap.scaled(w, h, Qt::KeepAspectRatio,
                                   Qt::SmoothTransformation);
        }
    }

    // 叠加蒙版
    if (m_maskOverlayVisible && !m_maskOverlay.isNull()) {
        QPainter painter(&pixmap);
        const QImage scaledMask = m_maskOverlay.scaled(
            w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        painter.drawImage(0, 0, scaledMask);
        painter.end();
    }
    if (m_maskOverlayVisible && !m_groundHintOverlay.isNull()) {
        QPainter painter(&pixmap);
        const QImage scaledHints = m_groundHintOverlay.scaled(
            w, h, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        painter.drawImage(0, 0, scaledHints);
    }

    m_renderedImageSize = QSizeF(pixmap.size());
    if (m_selectedPointX >= 0.0 && m_selectedPointY >= 0.0) {
        QPainter painter(&pixmap);
        drawSelectedPoint(painter);
    }

    m_imageLabel->setPixmap(pixmap);
    m_imageLabel->setFixedSize(pixmap.size());
    m_imageContainer->setMinimumSize(
        pixmap.width() + 2 * kPreviewSideInset,
        pixmap.height() + 2 * kPreviewVerticalInset);
}

bool PreviewPanel::imageSampleAt(const QPoint& labelPosition,
                                 const QImage*& image,
                                 int& x, int& y) const {
    const QImage& displayed = displayedImage();
    if (displayed.isNull()) return false;

    const int paneWidth = std::max(1, qRound(displayed.width() * m_zoom));
    const int paneHeight = std::max(1, qRound(displayed.height() * m_zoom));
    if (labelPosition.y() < 0 || labelPosition.y() >= paneHeight) return false;

    const int localX = labelPosition.x();
    image = &displayed;
    if (m_viewMode == 2 && hasComparison()) {
        if (localX < 0 || localX >= paneWidth) return false;
        if (localX < qRound(m_splitPosition * paneWidth)) {
            image = &m_beforeImage;
        } else {
            image = &m_afterImage;
        }
    } else if (localX < 0 || localX >= paneWidth) {
        return false;
    }

    x = static_cast<int>(
        static_cast<int64_t>(localX) * image->width() / paneWidth);
    y = static_cast<int>(
        static_cast<int64_t>(labelPosition.y()) * image->height() / paneHeight);
    return x >= 0 && x < image->width() && y >= 0 && y < image->height();
}

std::optional<QPointF> PreviewPanel::normalizedSampleAt(const QPointF& labelPosition) const {
    QSize size;
    QPoint pixel;
    if (inspectingOriginalPixels()) {
        size = m_fullResolutionSize;
        pixel = sourcePixelAt(labelPosition);
        if (pixel.x() < 0) return std::nullopt;
    } else {
        const QImage* image = nullptr;
        if (!imageSampleAt(labelPosition.toPoint(), image, pixel.rx(), pixel.ry())) {
            return std::nullopt;
        }
        size = image->size();
    }
    return QPointF((pixel.x() + 0.5) / size.width(),
                   (pixel.y() + 0.5) / size.height());
}

double PreviewPanel::maximumSafeZoom() const {
    const QImage& image = displayedImage();
    if (image.isNull()) return 1.0;

    // A scaled QPixmap may require several temporary copies. Bound it to about
    // 32 megapixels so zoom cannot allocate multiple gigabytes on a large frame.
    constexpr double maxRenderedPixels = 32.0 * 1024.0 * 1024.0;
    const double frameCount =
        (m_viewMode == 2 && hasComparison()) ? 3.0 : 1.0;
    const double pixels = static_cast<double>(image.width()) * image.height()
        * frameCount;
    return std::clamp(std::sqrt(maxRenderedPixels / std::max(1.0, pixels)), 1.0, 8.0);
}

const QImage& PreviewPanel::displayedImage() const {
    if (!m_scientificImage.isNull()) return m_scientificImage;
    if (m_viewMode == 0 && hasComparison()) return m_beforeImage;
    if ((m_viewMode == 1 || m_viewMode == 2) && hasComparison()) return m_afterImage;
    return m_currentImage;
}

void PreviewPanel::updateZoomDisplay() {
    const bool original = inspectingOriginalPixels();
    const bool cameraPreview = !m_currentFilePath.isEmpty();
    const bool history = isShowingHistoryResult();
    const QSize size = original ? m_fullResolutionSize : displayedImage().size();
    QString mode;
    if (original) {
        mode = QCoreApplication::translate("Nebulens", "成片原像素");
    } else if (cameraPreview) {
        mode = QCoreApplication::translate("Nebulens", "相机预览");
    } else if (history) {
        mode = QCoreApplication::translate("Nebulens", "只读历史预览");
    } else if (m_fullResolution) {
        mode = QCoreApplication::translate("Nebulens", "成片预览");
    } else {
        mode = QCoreApplication::translate("Nebulens", "预览");
    }
    QString status = QCoreApplication::translate("Nebulens", "%1 %2% · %3×%4")
        .arg(mode).arg(qRound(m_zoom * 100)).arg(size.width()).arg(size.height());
    if (m_scientificStretch) {
        status += QStringLiteral(" · ") + QCoreApplication::translate("Nebulens", "科学拉伸");
    } else if ((m_showingResult || history) && m_currentImage.colorSpace() == QColorSpace::SRgb) {
        status += QStringLiteral(" · sRGB");
    }
    m_bottomInfo->setText(status);

    const QString fileName = (cameraPreview || history) ? m_imageFileName : QString();
    m_bottomFileName->setText(fileName);
    m_bottomFileName->setToolTip(fileName.toHtmlEscaped());
    QStringList details;
    if (!m_imageFileName.isEmpty()) details << m_imageFileName;
    if (m_imageIso > 0) details << QStringLiteral("ISO %1").arg(m_imageIso);
    if (m_imageExposure > 0) details << formatExposureTime(m_imageExposure);
    if (m_imageFocalLength > 0) details << QStringLiteral("%1 mm").arg(m_imageFocalLength);
    m_bottomInfo->setToolTip(details.join(QStringLiteral(" · ")).toHtmlEscaped());
    if (!m_pointSelectionActive) m_mouseInfo->clear();
    if (m_zoomLabel) {
        m_zoomLabel->setText(QString("%1%").arg(qRound(m_zoom * 100)));
    }
    if (m_zoom100Btn) {
        m_zoom100Btn->setEnabled(!m_currentImage.isNull());
        const QString action = m_fullResolution && m_viewMode == 1
            ? QCoreApplication::translate("Nebulens", "显示原像素 (1)")
            : QCoreApplication::translate("Nebulens", "预览 100% (1)");
        m_zoom100Btn->setToolTip(action);
        m_zoom100Btn->setAccessibleName(action);
    }
    if (m_zoomInBtn) {
        const double visibleZoom = original
            ? m_renderedImageSize.width() / displayedImage().width() : m_zoom;
        const bool atLimit = visibleZoom >= maximumSafeZoom() - 0.0001;
        m_zoomInBtn->setEnabled(!m_currentImage.isNull() && !atLimit);
        m_zoomInBtn->setToolTip(atLimit
            ? QCoreApplication::translate("Nebulens", "已达安全缩放上限")
            : QCoreApplication::translate("Nebulens", "放大 (+)"));
    }
}

void PreviewPanel::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) {
        const double delta = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
        const QPointF anchor = m_scrollArea
            ? m_scrollArea->viewport()->mapFrom(this,
                  event->position().toPoint())
            : viewportCenter();
        animateZoomTo(m_zoom * delta, anchor);
        event->accept();
    } else {
        // 普通滚轮传递给滚动区域
        QWidget::wheelEvent(event);
    }
}

bool PreviewPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_canvasHost) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
            QTimer::singleShot(0, this,
                               [this]() { positionCanvasOverlays(); });
        }
        return QWidget::eventFilter(watched, event);
    }

    if (m_scrollArea && watched == m_scrollArea->viewport()) {
        if (event->type() == QEvent::Resize && !m_currentImage.isNull() &&
            !m_fitUpdatePending) {
            m_fitUpdatePending = true;
            QTimer::singleShot(0, this, [this]() {
                m_fitUpdatePending = false;
                if (m_currentImage.isNull()) return;
                if (m_fitToView) applyFitZoom();
                else if (m_unreachableInspectionCenter) {
                    restoreInspectionCenter(*m_unreachableInspectionCenter);
                }
            });
        }
        return QWidget::eventFilter(watched, event);
    }

    if (watched != m_imageLabel || m_currentImage.isNull()) {
        return QWidget::eventFilter(watched, event);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (event->type() == QEvent::DevicePixelRatioChange && inspectingOriginalPixels()) {
        const QPointF center = inspectionCenter();
        QTimer::singleShot(0, this, [this, center, key = m_currentContentKey]() {
            if (key != m_currentContentKey || !inspectingOriginalPixels()) return;
            applyZoom();
            restoreInspectionCenter(center);
        });
    }
#endif

    if (event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        if (wheel->modifiers() &
            (Qt::ControlModifier | Qt::MetaModifier)) {
            const QPointF anchor = m_scrollArea->viewport()->mapFrom(
                m_imageLabel, wheel->position().toPoint());
            const double factor = wheel->angleDelta().y() > 0
                ? 1.15 : 1.0 / 1.15;
            animateZoomTo(m_zoom * factor, anchor);
            return true;
        }
    }

    if (event->type() == QEvent::MouseButtonDblClick) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton &&
            !m_maskEditingActive && !m_pointSelectionActive) {
            if (m_fitToView) onZoom100();
            else onFitView();
            return true;
        }
    }

    if (event->type() == QEvent::MouseButtonPress) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (m_pointSelectionActive &&
            mouse->button() == Qt::RightButton) {
            setPointSelectionActive(false);
            m_mouseInfo->setText(QCoreApplication::translate("Nebulens", "手动灰点采样已取消"));
            return true;
        }
        if (mouse->button() == Qt::LeftButton) {
            if (m_viewMode == 2 && hasComparison() &&
                !m_maskEditingActive && !m_pointSelectionActive) {
                const int dividerX = qRound(m_splitPosition *
                                             m_imageLabel->width());
                if (std::abs(mouse->position().x() - dividerX) <= 14.0) {
                    m_splitDragging = true;
                    m_imageLabel->setCursor(Qt::SplitHCursor);
                    return true;
                }
            }
            if (m_maskEditingActive && !m_maskRefinementActive) {
                QPoint maskPoint;
                if (maskPositionAt(mouse->position().toPoint(), maskPoint)) {
                    m_maskPainting = true;
                    m_activeGroundHintStroke = {};
                    m_activeGroundHintStroke.radius = std::max(
                        1, m_maskBrushSize->value() / 2);
                    m_activeGroundHintStroke.points.push_back(maskPoint);
                    paintGroundHintSegment(
                        maskPoint, maskPoint,
                        m_activeGroundHintStroke.radius);
                    scheduleMaskDisplayRefresh();
                }
                return true;
            }
            if (m_pointSelectionActive) {
                if (const auto point = normalizedSampleAt(mouse->position())) {
                    setPointSelectionActive(false);
                    emit imagePointSelected(point->x(), point->y());
                }
                return true;
            }
            m_panning = true;
            m_lastPanPos = mouse->globalPosition().toPoint();
            updateImageCursor();
            return true;
        }
    }

    if (event->type() == QEvent::MouseMove) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (m_splitDragging && m_viewMode == 2 && hasComparison()) {
            const double nextPosition = std::clamp(
                mouse->position().x() /
                    std::max(1.0, static_cast<double>(m_imageLabel->width())),
                0.05, 0.95);
            if (std::abs(nextPosition - m_splitPosition) < 0.0015) {
                return true;
            }
            m_splitPosition = nextPosition;
            applyZoom();
            return true;
        }
        if (m_maskPainting && m_maskEditingActive) {
            QPoint maskPoint;
            if (maskPositionAt(mouse->position().toPoint(), maskPoint) &&
                (m_activeGroundHintStroke.points.empty() ||
                 m_activeGroundHintStroke.points.back() != maskPoint)) {
                const QPoint previous = m_activeGroundHintStroke.points.back();
                m_activeGroundHintStroke.points.push_back(maskPoint);
                paintGroundHintSegment(
                    previous, maskPoint, m_activeGroundHintStroke.radius);
                scheduleMaskDisplayRefresh();
            }
            return true;
        }
        if (m_panning) {
            const QPoint global = mouse->globalPosition().toPoint();
            const QPoint delta = global - m_lastPanPos;
            m_lastPanPos = global;
            auto* horizontal = m_scrollArea->horizontalScrollBar();
            auto* vertical = m_scrollArea->verticalScrollBar();
            const QPoint previous(horizontal->value(), vertical->value());
            horizontal->setValue(previous.x() - delta.x());
            vertical->setValue(previous.y() - delta.y());
            if (QPoint(horizontal->value(), vertical->value()) != previous) {
                m_unreachableInspectionCenter.reset();
            }
        }

        int x = -1;
        int y = -1;
        QRgb pixel = 0;
        bool found = false;
        if (inspectingOriginalPixels()) {
            const QPoint source = sourcePixelAt(mouse->position());
            x = source.x();
            y = source.y();
            if (x >= 0) {
                const size_t offset = (static_cast<size_t>(y) * m_fullResolutionSize.width() + x) * 3;
                const auto* input = m_fullResolution->data() + offset;
                const auto& lookup = displayTransfer();
                pixel = qRgb(lookup[input[0]], lookup[input[1]], lookup[input[2]]);
                found = true;
            }
        } else {
            const QImage* sampled = nullptr;
            if (imageSampleAt(mouse->position().toPoint(), sampled, x, y)) {
                pixel = sampled->pixel(x, y);
                found = true;
            }
        }
        if (found) {
            emit mousePixelInfo(x, y, qRed(pixel), qGreen(pixel), qBlue(pixel));
            m_mouseInfo->setText(
                QCoreApplication::translate("Nebulens", "%1,%2 · RGB %3, %4, %5")
                    .arg(x).arg(y)
                    .arg(qRed(pixel)).arg(qGreen(pixel)).arg(qBlue(pixel)));
        } else {
            m_mouseInfo->clear();
        }
        return true;
    }

    if (event->type() == QEvent::MouseButtonRelease) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton) {
            if (m_splitDragging) {
                m_splitDragging = false;
                updateImageCursor();
                return true;
            }
            if (m_maskPainting) {
                m_maskPainting = false;
                if (!m_activeGroundHintStroke.points.empty()) {
                    m_groundHintStrokes.push_back(m_activeGroundHintStroke);
                    m_activeGroundHintStroke = {};
                    startMaskRefinement();
                }
                return true;
            }
            m_panning = false;
            updateImageCursor();
            return true;
        }
    }

    if (event->type() == QEvent::Leave) {
        m_mouseInfo->clear();
    }
    return QWidget::eventFilter(watched, event);
}

void PreviewPanel::fitToView() {
    onFitView();
}

void PreviewPanel::resetZoom() {
    onZoom100();
}

void PreviewPanel::setBeforeAfterMode(bool enabled) {
    onViewModeChanged(enabled ? 2 : 1);
}

void PreviewPanel::cycleComparisonMode() {
    if (!hasComparison()) return;
    onViewModeChanged((m_viewMode + 1) % 3);
}

void PreviewPanel::showSplitComparison() {
    if (hasComparison()) onViewModeChanged(2);
}

void PreviewPanel::toggleMaskOverlay() {
    if (hasMaskData()) setMaskOverlayVisible(!m_maskOverlayVisible);
}

void PreviewPanel::beginPointSelection() {
    if (m_showingResult) setPointSelectionActive(true);
}

void PreviewPanel::cancelInteractiveMode() {
    setPointSelectionActive(false);
    m_maskPainting = false;
    if (m_maskBrushBtn) m_maskBrushBtn->setChecked(false);
    updateImageCursor();
}

void PreviewPanel::adjustMaskBrushSize(int delta) {
    if (!m_maskBrushSize || !m_maskEditControls ||
        !m_maskEditControls->isVisible()) return;
    m_maskBrushSize->setValue(std::clamp(
        m_maskBrushSize->value() + delta,
        m_maskBrushSize->minimum(), m_maskBrushSize->maximum()));
}

void PreviewPanel::zoomIn() {
    onZoomIn();
}

void PreviewPanel::zoomOut() {
    onZoomOut();
}

void PreviewPanel::setBeforeImage(const QImage& image) {
    m_beforeImage = image;
    if (!m_beforeImage.isNull() && !m_afterImage.isNull()) {
        setComparisonImages(m_beforeImage, m_afterImage);
    }
}

void PreviewPanel::setAfterImage(const QImage& image) {
    m_afterImage = image;
    if (!m_beforeImage.isNull() && !m_afterImage.isNull()) {
        setComparisonImages(m_beforeImage, m_afterImage);
    }
}

void PreviewPanel::setComparisonImages(const QImage& before, const QImage& after) {
    if (before.isNull() || after.isNull() || before.size() != after.size()) {
        resetComparison();
        return;
    }
    if (after.cacheKey() != m_currentImage.cacheKey()) clearFullResolutionSource();
    const bool replacingExistingComparison = hasComparison();
    m_beforeImage = before;
    m_afterImage = after;
    invalidateComparisonRenderCache();
    m_currentImage = after;
    m_viewMode = 1;
    m_beforeAfterMode = false;
    if (!replacingExistingComparison) m_splitPosition = 0.5;
    updateComparisonButtons();
    if (m_compareControl) m_compareControl->setVisible(true);
    emit comparisonAvailabilityChanged(true);
    emit beforeAfterModeChanged(false);
    showImageCanvas();
    // A direct setComparisonImages() call may occur before Qt has laid out the
    // newly visible scroll area. Render once at the current zoom immediately;
    // the queued fit pass then refines it when viewport geometry is available.
    applyZoom();
    if (m_fitToView) {
        QTimer::singleShot(0, this, [this]() {
            if (m_fitToView && hasComparison()) applyFitZoom();
        });
    }
    updateZoomDisplay();
}

bool PreviewPanel::hasComparison() const {
    return !m_beforeImage.isNull() && !m_afterImage.isNull()
        && m_beforeImage.size() == m_afterImage.size();
}

bool PreviewPanel::isShowingResult() const {
    return m_showingResult;
}

void PreviewPanel::setResultAvailable(bool available, bool viewingResult) {
    if (m_resultBtn) {
        m_resultBtn->setVisible(available && !viewingResult);
        positionCanvasOverlays();
    }
}

void PreviewPanel::showResultSummary(const QString& summary) {
    if (!m_resultSummary || !m_resultSummaryLabel || summary.isEmpty()) return;
    m_resultSummaryLabel->setText(summary);
    m_resultSummary->show();
    positionCanvasOverlays();
    if (m_resultSummaryTimer) m_resultSummaryTimer->start();
}

void PreviewPanel::clearComparison() {
    const QPointF center = inspectionCenter();
    resetComparison();
    updateImageDisplay();
    restoreInspectionCenter(center);
    updateZoomDisplay();
}

void PreviewPanel::resetComparison() {
    m_beforeImage = QImage();
    m_afterImage = QImage();
    m_viewMode = 1;
    m_beforeAfterMode = false;
    m_splitPosition = 0.5;
    invalidateComparisonRenderCache();
    updateComparisonButtons();
    if (m_compareControl) m_compareControl->setVisible(false);
    emit comparisonAvailabilityChanged(false);
    emit beforeAfterModeChanged(false);
}

void PreviewPanel::invalidateComparisonRenderCache() {
    m_scaledBeforeCache = QPixmap();
    m_scaledAfterCache = QPixmap();
    m_splitComposite = QPixmap();
    m_scaledComparisonSize = QSize();
}

QImage PreviewPanel::currentImage() const {
    return m_currentImage;
}

void PreviewPanel::setMaskOverlay(const std::vector<uint8_t>& mask, int w, int h) {
    applyMaskOverlay(mask, w, h, false, true);
}

void PreviewPanel::restoreEditedMask(const std::vector<uint8_t>& mask,
                                     int w, int h) {
    applyMaskOverlay(mask, w, h, true, false);
}

void PreviewPanel::applyMaskOverlay(const std::vector<uint8_t>& mask,
                                    int w, int h, bool userEdited,
                                    bool notify) {
    if (w <= 0 || h <= 0 ||
        mask.size() != static_cast<size_t>(w) * h) return;
    ++m_maskRefinementGeneration;
    m_initialMask.resize(mask.size());
    std::transform(mask.begin(), mask.end(), m_initialMask.begin(),
                   [](uint8_t value) { return value >= 128 ? 255 : 0; });
    m_editedMask = m_initialMask;
    m_editedMaskWidth = w;
    m_editedMaskHeight = h;
    m_groundHints.assign(mask.size(), 0);
    m_groundHintStrokes.clear();
    m_groundHintOverlay = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    m_groundHintOverlay.fill(Qt::transparent);
    m_maskOverlayVisible = true;
    m_maskEditingActive = true;
    m_maskHasUserEdits = userEdited;
    m_maskRefinementActive = false;
    if (m_maskBrushBtn) m_maskBrushBtn->setChecked(true);
    if (m_maskEditControls) m_maskEditControls->setVisible(true);
    if (m_maskOverlayBtn) m_maskOverlayBtn->setVisible(true);
    setMaskOverlayVisible(true);
    positionCanvasOverlays();
    rebuildMaskOverlay();
    updateImageDisplay();
    if (notify) emit editedMaskChanged();
}

void PreviewPanel::clearMaskOverlay() {
    ++m_maskRefinementGeneration;
    m_maskOverlay = QImage();
    m_groundHintOverlay = QImage();
    m_maskOverlayVisible = false;
    m_maskEditingActive = false;
    m_maskHasUserEdits = false;
    m_maskPainting = false;
    m_maskRefinementActive = false;
    m_initialMask.clear();
    m_editedMask.clear();
    m_groundHints.clear();
    m_groundHintStrokes.clear();
    m_editedMaskWidth = 0;
    m_editedMaskHeight = 0;
    if (m_maskEditControls) m_maskEditControls->setVisible(false);
    m_maskLegend->hide();
    if (m_maskOverlayBtn) m_maskOverlayBtn->setVisible(false);
    if (m_maskOverlayBtn) m_maskOverlayBtn->setChecked(false);
    positionCanvasOverlays();
    updateImageDisplay();
}

bool PreviewPanel::hasEditedMask() const {
    return m_maskHasUserEdits && hasMaskData();
}

bool PreviewPanel::hasMaskData() const {
    return !m_editedMask.empty() &&
        m_editedMaskWidth > 0 && m_editedMaskHeight > 0;
}

bool PreviewPanel::maskPositionAt(const QPoint& labelPosition,
                                  QPoint& maskPoint) const {
    if (!hasMaskData()) return false;
    const auto point = normalizedSampleAt(labelPosition);
    if (!point) return false;
    maskPoint.setX(std::min(m_editedMaskWidth - 1, qFloor(point->x() * m_editedMaskWidth)));
    maskPoint.setY(std::min(m_editedMaskHeight - 1, qFloor(point->y() * m_editedMaskHeight)));
    return true;
}

void PreviewPanel::rebuildMaskOverlay() {
    if (!hasMaskData()) return;
    const QColor skyColor = StyleTokens::Colors::fromHex(
        StyleTokens::Colors::kMaskSky);
    const QColor groundColor = StyleTokens::Colors::fromHex(
        StyleTokens::Colors::kMaskGround);
    m_maskOverlay = QImage(m_editedMaskWidth, m_editedMaskHeight,
                           QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < m_editedMaskHeight; ++y) {
        auto* row = reinterpret_cast<QRgb*>(m_maskOverlay.scanLine(y));
        for (int x = 0; x < m_editedMaskWidth; ++x) {
            const float sky = m_editedMask[
                static_cast<size_t>(y) * m_editedMaskWidth + x] / 255.0f;
            const auto mix = [sky](int ground, int skyValue) {
                return qRound(ground + sky * (skyValue - ground));
            };
            row[x] = qPremultiply(qRgba(
                mix(groundColor.red(), skyColor.red()),
                mix(groundColor.green(), skyColor.green()),
                mix(groundColor.blue(), skyColor.blue()),
                mix(groundColor.alpha(), skyColor.alpha())));
        }
    }
}

void PreviewPanel::paintGroundHintSegment(const QPoint& from,
                                           const QPoint& to, int radius) {
    if (m_groundHints.empty() || m_groundHintOverlay.isNull()) return;
    const int dx = to.x() - from.x();
    const int dy = to.y() - from.y();
    const int steps = std::max(1, static_cast<int>(
        std::ceil(std::hypot(dx, dy) / std::max(1.0, radius * 0.35))));
    for (int step = 0; step <= steps; ++step) {
        const int cx = qRound(from.x() + dx * (step / static_cast<double>(steps)));
        const int cy = qRound(from.y() + dy * (step / static_cast<double>(steps)));
        const int minX = std::max(0, cx - radius);
        const int maxX = std::min(m_editedMaskWidth - 1, cx + radius);
        const int minY = std::max(0, cy - radius);
        const int maxY = std::min(m_editedMaskHeight - 1, cy + radius);
        for (int y = minY; y <= maxY; ++y) {
            auto* overlay = reinterpret_cast<QRgb*>(
                m_groundHintOverlay.scanLine(y));
            for (int x = minX; x <= maxX; ++x) {
                const int px = x - cx;
                const int py = y - cy;
                if (px * px + py * py > radius * radius) continue;
                m_groundHints[static_cast<size_t>(y) * m_editedMaskWidth + x] = 255;
                overlay[x] = qPremultiply(qRgba(242, 182, 90, 185));
            }
        }
    }
}

void PreviewPanel::rebuildGroundHints() {
    m_groundHints.assign(
        static_cast<size_t>(m_editedMaskWidth) * m_editedMaskHeight, 0);
    m_groundHintOverlay = QImage(
        m_editedMaskWidth, m_editedMaskHeight,
        QImage::Format_ARGB32_Premultiplied);
    m_groundHintOverlay.fill(Qt::transparent);
    for (const GroundHintStroke& stroke : m_groundHintStrokes) {
        if (stroke.points.empty()) continue;
        paintGroundHintSegment(stroke.points.front(), stroke.points.front(),
                               stroke.radius);
        for (int index = 1; index < stroke.points.size(); ++index) {
            paintGroundHintSegment(stroke.points[index - 1],
                                   stroke.points[index], stroke.radius);
        }
    }
}

void PreviewPanel::setMaskRefinementBusy(bool busy) {
    m_maskRefinementActive = busy;
    for (QWidget* control : {static_cast<QWidget*>(m_maskBrushBtn),
                             static_cast<QWidget*>(m_maskBrushSize),
                             static_cast<QWidget*>(m_maskUndoBtn),
                             static_cast<QWidget*>(m_maskResetBtn),
                             static_cast<QWidget*>(m_maskDoneBtn)}) {
        if (control) control->setEnabled(!busy);
    }
    if (m_mouseInfo) {
        m_mouseInfo->setText(busy
            ? QCoreApplication::translate("Nebulens", "正在根据笔迹贴合地景边缘...")
            : QCoreApplication::translate("Nebulens", "橙色笔迹 · 青灰为天空，琥珀为地景"));
    }
}

void PreviewPanel::startMaskRefinement() {
    if (!hasMaskData() || m_groundHints.empty() ||
        m_maskRefinementActive) return;
    const uint64_t generation = ++m_maskRefinementGeneration;
    const QImage preview = m_currentImage;
    const std::vector<uint8_t> initial = m_initialMask;
    const std::vector<uint8_t> hints = m_groundHints;
    const int width = m_editedMaskWidth;
    const int height = m_editedMaskHeight;
    setMaskRefinementBusy(true);
    emit maskRefinementStarted();
    QPointer<PreviewPanel> safePanel(this);
    m_previewPool.start([safePanel, generation, preview, initial, hints,
                         width, height]() {
        std::vector<uint8_t> refined;
        const bool success = SkyGroundMask::refineWithGroundHints(
            preview, initial, hints, width, height, refined);
        if (!safePanel) return;
        QMetaObject::invokeMethod(safePanel.data(),
            [safePanel, generation, success, refined = std::move(refined)]() mutable {
                if (!safePanel || generation !=
                        safePanel->m_maskRefinementGeneration) return;
                if (success && !refined.empty()) {
                    safePanel->m_editedMask = std::move(refined);
                    safePanel->m_maskHasUserEdits = true;
                    safePanel->rebuildMaskOverlay();
                    emit safePanel->editedMaskChanged();
                }
                safePanel->setMaskRefinementBusy(false);
                safePanel->updateImageDisplay();
                emit safePanel->maskRefinementFinished(success);
            }, Qt::QueuedConnection);
    });
}

void PreviewPanel::undoGroundHint() {
    if (m_maskRefinementActive || m_groundHintStrokes.empty()) return;
    m_groundHintStrokes.removeLast();
    rebuildGroundHints();
    if (m_groundHintStrokes.empty()) {
        m_editedMask = m_initialMask;
        m_maskHasUserEdits = false;
        rebuildMaskOverlay();
        updateImageDisplay();
        emit editedMaskChanged();
    } else {
        startMaskRefinement();
    }
}

void PreviewPanel::resetGroundHints() {
    if (m_maskRefinementActive || m_initialMask.empty()) return;
    ++m_maskRefinementGeneration;
    m_groundHintStrokes.clear();
    rebuildGroundHints();
    m_editedMask = m_initialMask;
    m_maskHasUserEdits = false;
    rebuildMaskOverlay();
    updateImageDisplay();
    emit editedMaskChanged();
}

void PreviewPanel::scheduleMaskDisplayRefresh() {
    if (m_maskDisplayRefreshPending) return;
    m_maskDisplayRefreshPending = true;
    QTimer::singleShot(32, this, [this]() {
        m_maskDisplayRefreshPending = false;
        if (m_maskOverlayVisible) updateImageDisplay();
    });
}

QString PreviewPanel::formatExposureTime(double seconds) const {
    if (seconds >= 1.0) {
        return QString("%1s").arg(seconds, 0, 'f', 1);
    } else if (seconds > 0) {
        return QString("1/%1s").arg(qRound(1.0 / seconds));
    }
    return QString();
}
