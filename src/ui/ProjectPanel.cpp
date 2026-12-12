#include "ProjectPanel.h"
#include "FileDialogUtils.h"
#include "StyleTokens.h"
#include "UiAssets.h"
#include "../core/ThumbnailGenerator.h"
#include <QCoreApplication>
#include <QComboBox>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QMenu>
#include <QAction>
#include <QDesktopServices>
#include <QCryptographicHash>
#include <QMouseEvent>
#include <QEnterEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace {

constexpr int kCardWidth = 104;
constexpr int kCardHeight = 84;
constexpr int kCardInset = 5;
constexpr int kNameHeight = 17;
constexpr int kNameGap = 3;
constexpr int kStatusInset = 4;
constexpr int kStatusHeight = 18;

QRect thumbnailRect(const QRect& card) {
    return card.adjusted(kCardInset, kCardInset, -kCardInset,
                         -kCardInset - kNameHeight - kNameGap);
}

void setStringProperty(QObject* object, const char* propertyName,
                       const char* value) {
    object->setProperty(propertyName, QString::fromLatin1(value));
}

void refreshStyle(QWidget* widget) {
    if (!widget || !widget->style()) return;
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

QString formatExposure(double exposureTime) {
    if (exposureTime <= 0.0) {
        return QCoreApplication::translate("Nebulens", "曝光 --");
    }

    if (exposureTime >= 1.0) {
        const int decimals = exposureTime < 10.0 ? 1 : 0;
        return QCoreApplication::translate("Nebulens", "%1 s").arg(exposureTime, 0, 'f', decimals);
    }

    return QCoreApplication::translate("Nebulens", "1/%1 s").arg(qRound(1.0 / exposureTime));
}

QString formatMetadata(const FileItem& item) {
    if (item.metadataFailed) {
        return QCoreApplication::translate("Nebulens", "RAW 读取失败");
    }
    if (!item.metadataLoaded) {
        return QCoreApplication::translate("Nebulens", "正在读取元数据...");
    }
    const QString iso = item.iso > 0
        ? QCoreApplication::translate("Nebulens", "ISO %1").arg(item.iso)
        : QCoreApplication::translate("Nebulens", "ISO --");
    const QString focalLength = item.focalLength > 0
        ? QCoreApplication::translate("Nebulens", "%1 mm").arg(item.focalLength)
        : QCoreApplication::translate("Nebulens", "焦距 --");
    return QCoreApplication::translate("Nebulens", "%1 · %2 · %3")
        .arg(iso, formatExposure(item.exposureTime), focalLength);
}

} // namespace

// ==================== FileCard ====================

FileCard::FileCard(const FileItem& item, QWidget* parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_Hover, true);
    setCursor(Qt::PointingHandCursor);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setFocusPolicy(Qt::StrongFocus);

    m_nameLabel = new QLabel(this);
    m_nameLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_nameLabel->setObjectName(QStringLiteral("filmstripFileName"));
    m_nameLabel->setTextFormat(Qt::PlainText);
    m_nameLabel->setAlignment(Qt::AlignCenter);
    m_nameLabel->setContentsMargins(4, 0, 4, 0);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_statusLabel->setObjectName(QStringLiteral("filmstripStatus"));
    m_statusLabel->setAlignment(Qt::AlignCenter);

    setFixedSize(kCardWidth, kCardHeight);
    updateFromItem(item);
}

void FileCard::updateFromItem(const FileItem& item) {
    m_isReference = item.isReferenceFrame;
    m_isExcluded = item.isExcluded;
    if (m_fileName != item.fileName) {
        m_fileName = item.fileName;
        m_nameLabel->setToolTip(m_fileName);
        updateElidedName();
    }
    m_thumbnail = item.thumbnail;
    m_thumbnailFailed = item.thumbnailFailed || item.metadataFailed;
    m_metadata = formatMetadata(item);
    updateStyle();
}

void FileCard::setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    updateStyle();
}

void FileCard::setAutomaticReference(bool active) {
    if (m_isAutomaticReference == active) return;
    m_isAutomaticReference = active;
    updateStyle();
}

void FileCard::updateStyle() {
    setProperty("selected", m_selected);
    setProperty("reference", m_isReference);
    setProperty("automaticReference", m_isAutomaticReference);
    setProperty("excluded", m_isExcluded);

    QString status;
    if (m_isReference && m_isExcluded) {
        status = QCoreApplication::translate("Nebulens", "参考 / 排除");
    } else if (m_isReference) {
        status = QCoreApplication::translate("Nebulens", "手选参考");
    } else if (m_isExcluded) {
        status = QCoreApplication::translate("Nebulens", "已排除");
    } else if (m_isAutomaticReference) {
        status = QCoreApplication::translate("Nebulens", "自动参考");
    }
    m_statusLabel->setText(status);
    if (!status.isEmpty()) layoutStatus();
    m_statusLabel->setVisible(!status.isEmpty());

    QStringList description{m_fileName};
    if (m_selected) {
        description.append(QCoreApplication::translate("Nebulens", "正在查看"));
    }
    if (!status.isEmpty()) description.append(status);
    description.append(m_metadata);
    const QString text = description.join(QStringLiteral(" · "));
    setAccessibleName(text);
    setToolTip(text);

    update();
}

void FileCard::updateElidedName() {
    m_nameLabel->ensurePolished();
    const int availableWidth = m_nameLabel->contentsRect().width();
    if (availableWidth <= 0) {
        m_nameLabel->setText(m_fileName);
        return;
    }
    m_nameLabel->setText(
        m_nameLabel->fontMetrics().elidedText(m_fileName, Qt::ElideLeft, availableWidth)
    );
}

void FileCard::layoutStatus() {
    const QRect preview = thumbnailRect(rect());
    const int badgeWidth = std::min(m_statusLabel->sizeHint().width(),
                                    preview.width() - 2 * kStatusInset);
    m_statusLabel->setGeometry(preview.right() + 1 - kStatusInset - badgeWidth,
                               preview.top() + kStatusInset,
                               badgeWidth, kStatusHeight);
}

void FileCard::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit clicked();
    }
    QWidget::mousePressEvent(event);
}

void FileCard::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        emit clicked();
        event->accept();
        return;
    }
    if (event->modifiers() == Qt::NoModifier &&
        (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
        const int next = layoutDirection() == Qt::RightToLeft ? -1 : 1;
        emit browseRequested(event->key() == Qt::Key_Right ? next : -next);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void FileCard::enterEvent(QEnterEvent* event) {
    m_hovered = true;
    setProperty("hovered", true);
    update();
    QWidget::enterEvent(event);
}

void FileCard::leaveEvent(QEvent* event) {
    m_hovered = false;
    setProperty("hovered", false);
    update();
    QWidget::leaveEvent(event);
}

void FileCard::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    if (event->reason() != Qt::MouseFocusReason) emit clicked();
    update();
}

void FileCard::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

void FileCard::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);

    using namespace StyleTokens::Colors;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF edge = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
    constexpr qreal radius = StyleTokens::Radius::kSmall + 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(fromHex(m_hovered ? kBackgroundOverlay : kBackgroundRaised));
    painter.drawRoundedRect(edge, radius, radius);

    const QRectF preview = thumbnailRect(rect());
    QPainterPath clip;
    clip.addRoundedRect(preview, StyleTokens::Radius::kSmall,
                        StyleTokens::Radius::kSmall);
    painter.save();
    painter.setClipPath(clip);
    painter.fillRect(preview, fromHex(kBackgroundCanvas));
    if (!m_thumbnail.isNull()) {
        const QSize scaled = m_thumbnail.size().scaled(
            preview.size().toSize(), Qt::KeepAspectRatioByExpanding);
        const QRectF target(preview.center() - QPointF(scaled.width() / 2.0,
                                                      scaled.height() / 2.0),
                            scaled);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target, m_thumbnail, QRectF(m_thumbnail.rect()));
        if (m_isExcluded) painter.fillRect(preview, QColor(0, 0, 0, 48));
    } else {
        painter.setPen(fromHex(m_thumbnailFailed ? kWarning : kTextFaint));
        QFont hint = font();
        hint.setPixelSize(11);
        painter.setFont(hint);
        painter.drawText(preview, Qt::AlignCenter, m_thumbnailFailed
            ? QCoreApplication::translate("Nebulens", "无预览")
            : QCoreApplication::translate("Nebulens", "读取中…"));
    }
    painter.restore();

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(fromHex(m_selected ? kAccentStrong : kLineSubtle), 1.0));
    painter.drawRoundedRect(edge, radius, radius);
    if (hasFocus()) {
        painter.setPen(QPen(fromHex(kAccent), 1.0, Qt::DashLine));
        painter.drawRoundedRect(edge.adjusted(2, 2, -2, -2), radius - 2, radius - 2);
    }
}

void FileCard::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const QRect preview = thumbnailRect(rect());
    m_nameLabel->setGeometry(preview.left(), preview.bottom() + 1 + kNameGap,
                             preview.width(), kNameHeight);
    layoutStatus();
    updateElidedName();
}

// ==================== ProjectPanel ====================

ProjectPanel::ProjectPanel(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
    setAcceptDrops(true);

    m_thumbnailGen = new ThumbnailGenerator(this);
    connect(m_thumbnailGen, &ThumbnailGenerator::thumbnailReady,
            this, &ProjectPanel::onThumbnailReady);
    connect(m_thumbnailGen, &ThumbnailGenerator::metadataReady,
            this, &ProjectPanel::onMetadataReady);
    m_undoTimer = new QTimer(this);
    m_undoTimer->setSingleShot(true);
    m_undoTimer->setInterval(5000);
    connect(m_undoTimer, &QTimer::timeout, this, [this]() {
        m_lastRemovedItem.reset();
        m_lastRemovedIndex = -1;
        emit undoAvailabilityChanged(false, QString());
    });
}

ProjectPanel::~ProjectPanel() = default;

void ProjectPanel::setScene(ProcessingScene scene) {
    if (m_sceneCombo) {
        const int index = m_sceneCombo->findData(static_cast<int>(scene));
        if (index < 0) return;
        const QSignalBlocker blocker(m_sceneCombo);
        m_sceneCombo->setCurrentIndex(index);
    }

    if (m_scene != scene) setAutomaticReference({});
    m_scene = scene;
    if (m_calibrationSummary) {
        m_calibrationSummary->setVisible(scene == ProcessingScene::DeepSky);
    }
    updateBottomBar();
}

ProcessingScene ProjectPanel::currentScene() const {
    return m_scene;
}

void ProjectPanel::setEditingEnabled(bool enabled) {
    if (m_editingEnabled == enabled) return;
    m_editingEnabled = enabled;
    updateEditingState();
}

void ProjectPanel::setCalibrationSummary(
    const QString& dark, const QString& flat, const QString& bias,
    const QString& darkFlat, bool ready) {
    if (m_darkSummary) m_darkSummary->setText(dark);
    if (m_flatSummary) m_flatSummary->setText(flat);
    if (m_biasSummary) m_biasSummary->setText(bias);
    if (m_darkFlatSummary) m_darkFlatSummary->setText(darkFlat);
    if (m_calibrationReady) {
        m_calibrationReady->setText(
            ready ? QCoreApplication::translate("Nebulens", "已就绪")
                  : QCoreApplication::translate("Nebulens", "来源不完整"));
        m_calibrationReady->setProperty(
            StyleTokens::Properties::kStatusRole,
            QString::fromLatin1(
                ready ? StyleTokens::Properties::kSuccess
                      : StyleTokens::Properties::kWarning));
        refreshStyle(m_calibrationReady);
    }
}

void ProjectPanel::setupUI() {
    setObjectName("projectPanel");
    setStringProperty(this, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);

    setFixedHeight(StyleTokens::Layout::kFilmstripHeight);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    layout->addWidget(setupHeader());

    auto* contentWidget = new QWidget(this);
    contentWidget->setObjectName(QStringLiteral("filmstripContent"));
    setStringProperty(contentWidget, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);
    auto* contentLayout = new QVBoxLayout(contentWidget);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);

    setupEmptyState();
    contentLayout->addWidget(m_emptyState, 1);

    setupFileList();
    contentLayout->addWidget(m_scrollArea, 1);
    m_scrollArea->setVisible(false);

    layout->addWidget(contentWidget, 1);

    setupBottomBar();
    m_bottomLabel->hide();

    m_contextMenu = new QMenu(this);

    m_referenceAction = new QAction(QCoreApplication::translate("Nebulens", "设为参考帧"), this);
    connect(m_referenceAction, &QAction::triggered, this, &ProjectPanel::onSetReferenceFrame);
    m_contextMenu->addAction(m_referenceAction);

    m_excludeAction = new QAction(QCoreApplication::translate("Nebulens", "排除 / 恢复"), this);
    connect(m_excludeAction, &QAction::triggered, this, &ProjectPanel::onExcludeSelected);
    m_contextMenu->addAction(m_excludeAction);

    m_contextMenu->addSeparator();
    m_removeAction = new QAction(QCoreApplication::translate("Nebulens", "从列表移除"), this);
    connect(m_removeAction, &QAction::triggered, this, &ProjectPanel::onRemoveFromList);
    m_contextMenu->addAction(m_removeAction);

    m_contextMenu->addSeparator();
    m_revealAction = new QAction(QCoreApplication::translate("Nebulens", "在文件管理器中显示"), this);
    connect(m_revealAction, &QAction::triggered,
            this, &ProjectPanel::onRevealInFileManager);
    m_contextMenu->addAction(m_revealAction);

    m_metadataAction = new QAction(QCoreApplication::translate("Nebulens", "查看元数据"), this);
    connect(m_metadataAction, &QAction::triggered,
            this, &ProjectPanel::onViewMetadata);
    m_contextMenu->addAction(m_metadataAction);

    updateEditingState();
    updateBottomBar();
}

QWidget* ProjectPanel::setupHeader() {
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("filmstripHeader"));
    header->setFixedWidth(112);
    setStringProperty(header, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);

    auto* headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(13, 7, 10, 6);
    headerLayout->setSpacing(4);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(StyleTokens::Spacing::kBase);

    auto* titleLabel = new QLabel(
        QCoreApplication::translate("Nebulens", "亮场素材"), header);
    titleLabel->setObjectName(QStringLiteral("filmstripKicker"));
    titleRow->addWidget(titleLabel);

    titleRow->addStretch();

    m_headerImportBtn = new QPushButton(header);
    setStringProperty(m_headerImportBtn, StyleTokens::Properties::kVariant,
                      StyleTokens::Properties::kIcon);
    m_headerImportBtn->setIcon(UiAssets::icon(
        UiAssets::Glyph::Add,
        StyleTokens::Colors::fromHex(StyleTokens::Colors::kTextSecondary)));
    m_headerImportBtn->setIconSize(
        QSize(StyleTokens::Controls::kIconSize,
              StyleTokens::Controls::kIconSize));
    m_headerImportBtn->setCursor(Qt::PointingHandCursor);
    m_headerImportBtn->setToolTip(QCoreApplication::translate("Nebulens", "导入 RAW 素材"));
    m_headerImportBtn->setAccessibleName(m_headerImportBtn->toolTip());
    connect(m_headerImportBtn, &QPushButton::clicked,
            this, &ProjectPanel::onImportClicked);
    titleRow->addWidget(m_headerImportBtn);
    headerLayout->addLayout(titleRow);

    m_countLabel = new QLabel(QStringLiteral("0 / 0"), header);
    m_countLabel->setObjectName(QStringLiteral("filmstripCount"));
    setStringProperty(m_countLabel, StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kTitle);
    headerLayout->addWidget(m_countLabel);
    auto* hint = new QLabel(QCoreApplication::translate("Nebulens", "点击查看 · 空格排除"), header);
    hint->setToolTip(hint->text());
    hint->setText(QCoreApplication::translate("Nebulens", "空格排除"));
    setStringProperty(hint, StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kCaption);
    headerLayout->addWidget(hint);
    headerLayout->addStretch(1);
    return header;
}

QWidget* ProjectPanel::setupCalibrationSummary() {
    auto* panel = new QWidget(this);
    panel->setObjectName(QStringLiteral("calibrationSummary"));
    setStringProperty(panel, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(
        StyleTokens::Spacing::kPanelPadding,
        StyleTokens::Spacing::kControlGap,
        StyleTokens::Spacing::kPanelPadding,
        StyleTokens::Spacing::kControlGap);
    layout->setSpacing(StyleTokens::Spacing::kMicro);

    auto* titleRow = new QHBoxLayout();
    auto* title = new QLabel(QCoreApplication::translate("Nebulens", "校准帧"), panel);
    setStringProperty(title, StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kTitle);
    titleRow->addWidget(title);
    m_calibrationReady = new QLabel(QCoreApplication::translate("Nebulens", "来源不完整"), panel);
    setStringProperty(m_calibrationReady,
                      StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kCaption);
    titleRow->addWidget(m_calibrationReady);
    titleRow->addStretch();
    m_calibrationSettingsBtn = new QPushButton(
        QCoreApplication::translate("Nebulens", "设置"), panel);
    setStringProperty(m_calibrationSettingsBtn,
                      StyleTokens::Properties::kVariant,
                      StyleTokens::Properties::kGhost);
    m_calibrationSettingsBtn->setAccessibleName(
        QCoreApplication::translate("Nebulens", "设置深空校准帧"));
    connect(m_calibrationSettingsBtn, &QPushButton::clicked,
            this, &ProjectPanel::calibrationSettingsRequested);
    titleRow->addWidget(m_calibrationSettingsBtn);
    layout->addLayout(titleRow);

    const auto addRow = [panel, layout](const QString& name,
                                        QLabel*& valueLabel) {
        auto* row = new QHBoxLayout();
        row->setSpacing(StyleTokens::Spacing::kBase);
        auto* nameLabel = new QLabel(name, panel);
        nameLabel->setFixedWidth(64);
        setStringProperty(nameLabel, StyleTokens::Properties::kTextRole,
                          StyleTokens::Properties::kCaption);
        row->addWidget(nameLabel);
        valueLabel = new QLabel(QCoreApplication::translate("Nebulens", "未设置"), panel);
        setStringProperty(valueLabel, StyleTokens::Properties::kTextRole,
                          StyleTokens::Properties::kMono);
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(valueLabel, 1);
        layout->addLayout(row);
    };
    addRow(QStringLiteral("Dark"), m_darkSummary);
    addRow(QStringLiteral("Flat"), m_flatSummary);
    addRow(QStringLiteral("Bias"), m_biasSummary);
    addRow(QStringLiteral("Dark Flat"), m_darkFlatSummary);

    auto* divider = new QFrame(panel);
    setStringProperty(divider, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kSeparator);
    layout->addWidget(divider);
    return panel;
}

void ProjectPanel::setupEmptyState() {
    m_emptyState = new QWidget(this);
    setStringProperty(m_emptyState, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);
    m_emptyLayout = new QVBoxLayout(m_emptyState);
    m_emptyLayout->setContentsMargins(20, 10, 20, 10);
    m_emptyLayout->setSpacing(4);
    m_emptyLayout->setAlignment(Qt::AlignCenter);

    auto* promptLabel = new QLabel(
        QCoreApplication::translate("Nebulens", "暂无素材 · 可拖入"), m_emptyState);
    setStringProperty(promptLabel, StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kSecondary);
    promptLabel->setAlignment(Qt::AlignCenter);
    promptLabel->setWordWrap(false);
    m_emptyLayout->addWidget(promptLabel);

    m_emptyImportBtn = new QPushButton(QCoreApplication::translate("Nebulens", "选择文件"), m_emptyState);
    setStringProperty(m_emptyImportBtn, StyleTokens::Properties::kVariant,
                      StyleTokens::Properties::kGhost);
    m_emptyImportBtn->setCursor(Qt::PointingHandCursor);
    m_emptyImportBtn->setAccessibleName(
        QCoreApplication::translate("Nebulens", "选择 RAW 素材文件"));
    connect(m_emptyImportBtn, &QPushButton::clicked, this, &ProjectPanel::onImportClicked);
    m_emptyImportBtn->hide();
}

void ProjectPanel::setupFileList() {
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setObjectName(QStringLiteral("filmstripScroll"));
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setStringProperty(m_scrollArea, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);
    setStringProperty(m_scrollArea->viewport(),
                      StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);

    m_listContainer = new QWidget();
    m_listContainer->setObjectName(QStringLiteral("filmstripContent"));
    m_listContainer->setSizePolicy(QSizePolicy::Minimum,
                                   QSizePolicy::Fixed);
    setStringProperty(m_listContainer, StyleTokens::Properties::kUiRole,
                      StyleTokens::Properties::kPanel);
    m_listLayout = new QHBoxLayout(m_listContainer);
    m_listLayout->setSizeConstraint(QLayout::SetMinimumSize);
    m_listLayout->setContentsMargins(10, 4, 10, 4);
    m_listLayout->setSpacing(7);
    m_listLayout->addStretch();

    m_scrollArea->setWidget(m_listContainer);
}

void ProjectPanel::setupBottomBar() {
    m_bottomLabel = new QLabel(this);
    m_bottomLabel->setFixedHeight(32);
    m_bottomLabel->setContentsMargins(
        StyleTokens::Spacing::kPanelPadding, 0,
        StyleTokens::Spacing::kPanelPadding, 0);
    setStringProperty(m_bottomLabel, StyleTokens::Properties::kTextRole,
                      StyleTokens::Properties::kStatus);
    m_bottomLabel->setText(QCoreApplication::translate("Nebulens", "0 张 · 还需 2 张"));
}

void ProjectPanel::showFileList() {
    m_emptyState->setVisible(false);
    m_scrollArea->setVisible(true);
}

void ProjectPanel::showEmptyState() {
    m_emptyState->setVisible(true);
    m_scrollArea->setVisible(false);
}

void ProjectPanel::addFiles(const QStringList& filePaths) {
    if (!m_editingEnabled) return;

    QStringList thumbnailQueue;
    for (const QString& filePath : filePaths) {
        if (filePath.isEmpty() || findIndexByPath(filePath) >= 0) continue;

        FileItem item;
        item.filePath = filePath;
        item.fileName = QFileInfo(filePath).fileName();

        // 元数据提取已改为异步：由 ThumbnailGenerator 在 worker 线程加载
        // 完成后通过 metadataReady 信号传回主线程

        m_fileIndices.insert(filePath, m_fileItems.size());
        m_fileItems.append(item);
        addFileCard(item);
        thumbnailQueue.append(filePath);
    }
    if (thumbnailQueue.isEmpty()) return;
    setAutomaticReference({});

    const bool readdedRemovedFile = m_lastRemovedItem &&
        thumbnailQueue.contains(m_lastRemovedItem->filePath);
    if (readdedRemovedFile) {
        m_undoTimer->stop();
        m_lastRemovedItem.reset();
        m_lastRemovedIndex = -1;
    }
    showFileList();
    updateBottomBar();
    if (m_currentIndex < 0) {
        // Queue the other frames before requesting the first preview: a
        // cached preview can return synchronously.
        thumbnailQueue.removeAll(m_fileItems.first().filePath);
        m_pendingThumbnailPaths.append(thumbnailQueue);
        setCurrentIndex(0);
    } else {
        for (const QString& filePath : thumbnailQueue) {
            m_thumbnailGen->generateAsync(filePath, 96);
        }
    }
    if (readdedRemovedFile) emit undoAvailabilityChanged(false, QString());
    emit filesChanged();
}

void ProjectPanel::applyPreviewData(const QString& filePath,
                                    const QImage& image, int iso,
                                    double exposureTime, double aperture,
                                    int focalLength) {
    const int index = findIndexByPath(filePath);
    if (index < 0 || image.isNull()) return;
    m_fileItems[index].thumbnail = QPixmap::fromImage(image.scaled(
        96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_fileItems[index].hasThumbnail = true;
    m_fileItems[index].thumbnailFailed = false;
    m_fileItems[index].iso = iso;
    m_fileItems[index].exposureTime = exposureTime;
    m_fileItems[index].aperture = aperture;
    m_fileItems[index].focalLength = focalLength;
    m_fileItems[index].metadataLoaded = true;
    m_fileItems[index].metadataFailed = false;
    updateCard(index);
    m_pendingThumbnailPaths.removeAll(filePath);
    for (const QString& pending : std::exchange(
             m_pendingThumbnailPaths, QStringList())) {
        m_thumbnailGen->generateAsync(pending, 96);
    }
}

void ProjectPanel::requestThumbnail(const QString& filePath) {
    if (findIndexByPath(filePath) >= 0) {
        m_pendingThumbnailPaths.removeAll(filePath);
        m_thumbnailGen->generateAsync(filePath, 96);
    }
    for (const QString& pending : std::exchange(
             m_pendingThumbnailPaths, QStringList())) {
        m_thumbnailGen->generateAsync(pending, 96);
    }
}

void ProjectPanel::addFileCard(const FileItem& item, int index) {
    auto* card = new FileCard(item, m_listContainer);
    const QString path = item.filePath;
    connect(card, &FileCard::clicked, this, [this, path]() {
        setCurrentIndex(findIndexByPath(path));
    });
    connect(card, &FileCard::browseRequested, this, [this, path](int offset) {
        const int current = findIndexByPath(path);
        if (current < 0) return;
        const int adjacent = current + offset;
        if (adjacent >= 0 && adjacent < m_cards.size()) {
            m_cards[adjacent]->setFocus(Qt::OtherFocusReason);
        }
    });
    connect(card, &FileCard::customContextMenuRequested, this, [this, card, path](const QPoint& pos) {
        m_contextMenuIndex = findIndexByPath(path);
        if (m_contextMenuIndex < 0) return;
        const FileItem& item = m_fileItems[m_contextMenuIndex];
        m_referenceAction->setText(
            item.isReferenceFrame
                ? QCoreApplication::translate("Nebulens", "当前参考帧")
                : QCoreApplication::translate("Nebulens", "设为参考帧"));
        m_referenceAction->setEnabled(
            m_editingEnabled && !item.isReferenceFrame);
        m_excludeAction->setText(
            item.isExcluded
                ? QCoreApplication::translate("Nebulens", "恢复此帧")
                : QCoreApplication::translate("Nebulens", "排除此帧"));
        m_excludeAction->setEnabled(
            m_editingEnabled && (!item.isReferenceFrame || item.isExcluded));
        m_removeAction->setEnabled(m_editingEnabled);
        m_contextMenu->exec(card->mapToGlobal(pos));
        m_contextMenuIndex = -1;
    });
    const int insertionIndex = index < 0
        ? m_cards.size()
        : std::clamp(index, 0, static_cast<int>(m_cards.size()));
    m_cards.insert(insertionIndex, card);
    m_listLayout->insertWidget(insertionIndex, card);
}

void ProjectPanel::clearFiles() {
    if (!m_editingEnabled) return;

    const bool hadFiles = !m_fileItems.isEmpty();
    const bool hadSelection = m_currentIndex >= 0;
    const bool hadReference = !referenceFramePath().isEmpty();
    const bool hadUndo = m_lastRemovedItem.has_value();
    setAutomaticReference({});
    m_fileIndices.clear();
    while (!m_cards.isEmpty()) {
        auto* card = m_cards.takeLast();
        delete m_listLayout->takeAt(m_cards.size());
        card->hide();
        card->deleteLater();
    }
    m_fileItems.clear();
    m_thumbnailGen->cancelAll();
    m_pendingThumbnailPaths.clear();
    if (m_undoTimer) m_undoTimer->stop();
    m_lastRemovedItem.reset();
    m_lastRemovedIndex = -1;
    m_currentIndex = -1;
    m_contextMenuIndex = -1;
    showEmptyState();
    updateBottomBar();
    if (hadUndo) emit undoAvailabilityChanged(false, QString());
    if (hadSelection) emit fileSelected(QString());
    if (hadFiles) emit filesChanged();
    if (hadReference) emit referenceFrameChanged();
}

void ProjectPanel::removeSelected() {
    if (!m_editingEnabled) return;
    if (m_currentIndex < 0 || m_currentIndex >= m_cards.size()) return;

    removeAt(m_currentIndex);
}

void ProjectPanel::removeAt(int idx) {
    if (!m_editingEnabled || idx < 0 || idx >= m_cards.size()) return;
    setAutomaticReference({});

    // Keep the canvas and list selection in sync after removing the active
    // source. Selecting the nearest surviving frame also invalidates any
    // asynchronous preview result that may arrive for the removed file.
    m_lastRemovedItem = m_fileItems[idx];
    m_lastRemovedIndex = idx;
    const bool removedReference = m_lastRemovedItem->isReferenceFrame;
    const QString removedName = m_lastRemovedItem->fileName;
    m_pendingThumbnailPaths.removeAll(m_lastRemovedItem->filePath);
    if (m_undoTimer) m_undoTimer->start();

    const int previousCurrent = m_currentIndex;
    const bool removedCurrent = previousCurrent == idx;
    auto* card = m_cards.takeAt(idx);
    delete m_listLayout->takeAt(idx);
    m_fileIndices.remove(m_lastRemovedItem->filePath);
    m_fileItems.removeAt(idx);
    reindexFilesFrom(idx);
    m_contextMenuIndex = -1;
    m_currentIndex = removedCurrent ? -1
        : previousCurrent - (previousCurrent > idx ? 1 : 0);
    const int replacement = removedCurrent
        ? std::min(idx, static_cast<int>(m_cards.size()) - 1) : m_currentIndex;
    if (card->hasFocus() && replacement >= 0) {
        // Keep focus on the selection while deleting a focused card.
        const QSignalBlocker blocker(m_cards[replacement]);
        m_cards[replacement]->setFocus(Qt::OtherFocusReason);
    }
    card->hide();
    card->deleteLater();
    updateBottomBar();

    if (m_cards.isEmpty()) {
        showEmptyState();
        if (removedCurrent) emit fileSelected(QString());
    } else if (removedCurrent) {
        setCurrentIndex(replacement);
    }
    emit undoAvailabilityChanged(true, removedName);
    emit filesChanged();
    if (removedReference) emit referenceFrameChanged();
}

bool ProjectPanel::undoLastRemoval() {
    if (!m_editingEnabled || !m_lastRemovedItem) return false;
    setAutomaticReference({});
    if (m_undoTimer) m_undoTimer->stop();
    const int index = std::clamp(
        m_lastRemovedIndex, 0, static_cast<int>(m_fileItems.size()));
    const FileItem item = *m_lastRemovedItem;
    if (item.isReferenceFrame) {
        for (int i = 0; i < m_fileItems.size(); ++i) {
            if (!m_fileItems[i].isReferenceFrame) continue;
            m_fileItems[i].isReferenceFrame = false;
            updateCard(i);
        }
    }
    // Insertion shifts the old selection even when it occupied this index.
    if (m_currentIndex >= index) ++m_currentIndex;
    m_fileItems.insert(index, item);
    reindexFilesFrom(index);
    addFileCard(item, index);
    m_lastRemovedItem.reset();
    m_lastRemovedIndex = -1;
    m_contextMenuIndex = -1;
    showFileList();
    // Position the newly inserted card before scrolling to its selection.
    m_cards[index]->show();
    m_listLayout->activate();
    updateBottomBar();
    setCurrentIndex(index);
    emit undoAvailabilityChanged(false, QString());
    emit filesChanged();
    if (item.isReferenceFrame) emit referenceFrameChanged();
    return true;
}

void ProjectPanel::toggleSelectedExclusion() {
    toggleExclusionAt(m_currentIndex);
}

void ProjectPanel::toggleExclusionAt(int index) {
    if (!m_editingEnabled || index < 0 || index >= m_fileItems.size()) return;
    FileItem& item = m_fileItems[index];
    if (item.isReferenceFrame && !item.isExcluded) return;
    setAutomaticReference({});
    item.isExcluded = !item.isExcluded;
    updateCard(index);
    updateBottomBar();
    emit filesChanged();
}

void ProjectPanel::setReferenceFrame(const QString& filePath) {
    if (!m_editingEnabled) return;

    const int target = filePath.isEmpty() ? -1 : findIndexByPath(filePath);
    if (target < 0 && !filePath.isEmpty()) return;

    bool changed = false;
    bool inclusionChanged = false;
    for (int i = 0; i < m_fileItems.size(); ++i) {
        FileItem& item = m_fileItems[i];
        const bool isReference = i == target;
        const bool include = isReference && item.isExcluded;
        if (item.isReferenceFrame == isReference && !include) continue;
        item.isReferenceFrame = isReference;
        if (include) {
            item.isExcluded = false;
            inclusionChanged = true;
        }
        changed = true;
        updateCard(i);
    }
    if (!changed) return;
    setAutomaticReference({});
    updateBottomBar();
    // Refresh the reference candidates before publishing the new reference.
    if (inclusionChanged) emit filesChanged();
    emit referenceFrameChanged();
}

void ProjectPanel::setReferenceFrame(int index) {
    if (index < 0 || index >= m_fileItems.size()) return;
    setReferenceFrame(m_fileItems[index].filePath);
}

void ProjectPanel::setAutomaticReference(const QString& path) {
    const int target = findIndexByPath(path);
    const QString displayed = target >= 0 && !m_fileItems[target].isExcluded &&
            referenceFramePath().isEmpty() ? path : QString();
    if (m_automaticReferencePath == displayed) return;

    const int previous = findIndexByPath(m_automaticReferencePath);
    if (previous >= 0) m_cards[previous]->setAutomaticReference(false);
    m_automaticReferencePath = displayed;
    if (!displayed.isEmpty()) m_cards[target]->setAutomaticReference(true);
}

QStringList ProjectPanel::includedFilePaths() const {
    QStringList paths;
    for (const auto& item : m_fileItems) {
        if (!item.isExcluded) {
            paths.append(item.filePath);
        }
    }
    return paths;
}

QString ProjectPanel::referenceFramePath() const {
    for (const auto& item : m_fileItems) {
        if (item.isReferenceFrame) return item.filePath;
    }
    return QString();
}

QString ProjectPanel::processingSourceSignature() const {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const FileItem& item : m_fileItems) {
        if (item.isExcluded) continue;
        const QFileInfo info(item.filePath);
        QString identity = info.canonicalFilePath();
        if (identity.isEmpty()) identity = info.absoluteFilePath();
        const QByteArray encoded = identity.toUtf8();
        hash.addData(QByteArray::number(encoded.size()));
        hash.addData(QByteArrayView(":", 1));
        hash.addData(encoded);
        // Detect same-path replacements without reading the RAW payload.
        const QDateTime modified = info.lastModified();
        hash.addData(QByteArrayView(":", 1));
        hash.addData(QByteArray::number(info.size()));
        hash.addData(QByteArrayView(":", 1));
        hash.addData(modified.isValid()
            ? QByteArray::number(modified.toMSecsSinceEpoch()) : QByteArray("missing"));
        hash.addData(QByteArrayView("\n", 1));
    }
    return QString::fromLatin1(hash.result().toHex());
}

QStringList ProjectPanel::filePaths() const {
    return includedFilePaths();
}

QString ProjectPanel::currentFilePath() const {
    if (m_currentIndex < 0 || m_currentIndex >= m_fileItems.size()) {
        return QString();
    }
    return m_fileItems[m_currentIndex].filePath;
}

void ProjectPanel::setCurrentIndex(int index) {
    if (index < 0 || index >= m_fileItems.size()) return;
    if (m_currentIndex == index) {
        m_scrollArea->ensureWidgetVisible(m_cards[index], 8, 0);
        return;
    }

    setAutomaticReference({});
    // 清除旧选中
    if (m_currentIndex >= 0 && m_currentIndex < m_cards.size()) {
        m_cards[m_currentIndex]->setSelected(false);
    }

    m_currentIndex = index;
    m_cards[m_currentIndex]->setSelected(true);

    // 确保可见
    m_scrollArea->ensureWidgetVisible(m_cards[m_currentIndex], 8, 0);

    emit fileSelected(m_fileItems[m_currentIndex].filePath);
}

void ProjectPanel::updateCard(int index) {
    if (index < 0 || index >= m_cards.size()) return;
    m_cards[index]->updateFromItem(m_fileItems[index]);
}

void ProjectPanel::updateBottomBar() {
    const int total = m_fileItems.size();
    int excluded = 0;
    QString referenceName;
    for (const auto& item : m_fileItems) {
        if (item.isExcluded) {
            ++excluded;
        }
        if (item.isReferenceFrame) {
            referenceName = item.fileName;
        }
    }

    const int available = total - excluded;
    const int required = minimumFrameCount();
    const bool ready = available >= required;
    const QString status = ready
        ? QCoreApplication::translate("Nebulens", "已就绪")
        : QCoreApplication::translate("Nebulens", "还需 %1 张").arg(required - available);
    m_bottomLabel->setText(
        QCoreApplication::translate("Nebulens", "%1 张 · %2").arg(available).arg(status));

    const QString reference = referenceName.isEmpty()
        ? QCoreApplication::translate("Nebulens", "自动")
        : referenceName;
    m_bottomLabel->setToolTip(
        QCoreApplication::translate("Nebulens", "共 %1 张，排除 %2 张，参考帧：%3")
            .arg(total)
            .arg(excluded)
            .arg(reference));
    m_bottomLabel->setProperty(
        StyleTokens::Properties::kStatusRole,
        QString::fromLatin1(ready ? StyleTokens::Properties::kSuccess
                                  : StyleTokens::Properties::kWarning));
    refreshStyle(m_bottomLabel);
    if (m_countLabel) {
        m_countLabel->setText(QStringLiteral("%1 / %2")
                                  .arg(available)
                                  .arg(total));
    }
}

int ProjectPanel::minimumFrameCount() const {
    return scenePolicy(m_scene).minimumFrames;
}

void ProjectPanel::updateEditingState() {
    if (m_sceneCombo) m_sceneCombo->setEnabled(m_editingEnabled);
    if (m_headerImportBtn) m_headerImportBtn->setEnabled(m_editingEnabled);
    if (m_emptyImportBtn) m_emptyImportBtn->setEnabled(m_editingEnabled);
    if (m_calibrationSettingsBtn) {
        m_calibrationSettingsBtn->setEnabled(m_editingEnabled);
    }
    if (m_referenceAction) m_referenceAction->setEnabled(m_editingEnabled);
    if (m_excludeAction) m_excludeAction->setEnabled(m_editingEnabled);
    if (m_removeAction) m_removeAction->setEnabled(m_editingEnabled);
    setAcceptDrops(m_editingEnabled);
}

int ProjectPanel::findIndexByPath(const QString& filePath) const {
    return m_fileIndices.value(filePath, -1);
}

void ProjectPanel::reindexFilesFrom(int first) {
    for (int i = first; i < m_fileItems.size(); ++i) {
        m_fileIndices.insert(m_fileItems[i].filePath, i);
    }
}

void ProjectPanel::onThumbnailReady(const QString& filePath, const QPixmap& thumbnail) {
    int idx = findIndexByPath(filePath);
    if (idx < 0) return;
    if (thumbnail.isNull() && m_fileItems[idx].hasThumbnail) return;
    m_fileItems[idx].thumbnailFailed = thumbnail.isNull();
    m_fileItems[idx].thumbnail = thumbnail;
    m_fileItems[idx].hasThumbnail = !thumbnail.isNull();
    updateCard(idx);
}

void ProjectPanel::onMetadataReady(const QString& filePath, int iso,
                                   double exposureTime, double aperture,
                                   int focalLength, bool loaded) {
    int idx = findIndexByPath(filePath);
    if (idx < 0) return;
    m_fileItems[idx].iso = iso;
    m_fileItems[idx].exposureTime = exposureTime;
    m_fileItems[idx].aperture = aperture;
    m_fileItems[idx].focalLength = focalLength;
    m_fileItems[idx].metadataLoaded = loaded;
    m_fileItems[idx].metadataFailed = !loaded;
    updateCard(idx);
}

void ProjectPanel::onCustomContextMenu(const QPoint& pos) {
    Q_UNUSED(pos)
    // 通过卡片触发
}

void ProjectPanel::onExcludeSelected() {
    toggleExclusionAt(m_contextMenuIndex);
}

void ProjectPanel::onSetReferenceFrame() {
    if (!m_editingEnabled) return;
    if (m_contextMenuIndex < 0 || m_contextMenuIndex >= m_fileItems.size()) return;
    setReferenceFrame(m_fileItems[m_contextMenuIndex].filePath);
}

void ProjectPanel::onViewMetadata() {
    if (m_contextMenuIndex < 0 || m_contextMenuIndex >= m_fileItems.size()) return;
    emit requestMetadata(m_fileItems[m_contextMenuIndex].filePath);
}

void ProjectPanel::onRevealInFileManager() {
    if (m_contextMenuIndex < 0 || m_contextMenuIndex >= m_fileItems.size()) return;

    const QString filePath = m_fileItems[m_contextMenuIndex].filePath;
#if defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("/usr/bin/open"),
                            {QStringLiteral("-R"), filePath});
#elif defined(Q_OS_WIN)
    QProcess::startDetached(
        QStringLiteral("explorer.exe"),
        {QStringLiteral("/select,") + QDir::toNativeSeparators(filePath)});
#else
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QFileInfo(filePath).absolutePath()));
#endif
}

void ProjectPanel::onRemoveFromList() {
    if (!m_editingEnabled) return;
    if (m_contextMenuIndex < 0 || m_contextMenuIndex >= m_fileItems.size()) return;
    removeAt(m_contextMenuIndex);
}

void ProjectPanel::onImportClicked() {
    if (!m_editingEnabled) return;
    emit filesDropped(QStringList());
}

void ProjectPanel::dragEnterEvent(QDragEnterEvent* event) {
    if (m_editingEnabled && !FileDialogUtils::droppedRawFiles(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void ProjectPanel::dropEvent(QDropEvent* event) {
    if (!m_editingEnabled) {
        event->ignore();
        return;
    }

    const QStringList filePaths = FileDialogUtils::droppedRawFiles(event->mimeData());
    if (filePaths.isEmpty()) { event->ignore(); return; }
    addFiles(filePaths);
    emit filesDropped(filePaths);
    event->acceptProposedAction();
}
