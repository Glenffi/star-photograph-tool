#include "Toolbar.h"

#include "StyleTokens.h"
#include "UiAssets.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyleOptionComboBox>
#include <QStylePainter>

#include <algorithm>

namespace {

QIcon toolbarIcon(UiAssets::Glyph glyph, const char* ink) {
    return UiAssets::controlIcon(glyph, StyleTokens::Colors::fromHex(ink),
                                 StyleTokens::Controls::kIconSize);
}

class SceneComboBox final : public QComboBox {
public:
    explicit SceneComboBox(QWidget* parent)
        : QComboBox(parent),
          m_arrow(toolbarIcon(UiAssets::Glyph::ChevronDown,
                              StyleTokens::Colors::kTextSecondary)) {}

protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this);
        painter.setPen(palette().color(QPalette::Text));
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const QRect arrowSlot = style()->subControlRect(
            QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, this);

        // The scene picker uses the same arrow on each platform, while Qt
        // continues to own popup placement, selection and keyboard events.
        option.subControls &= ~QStyle::SC_ComboBoxArrow;
        painter.drawComplexControl(QStyle::CC_ComboBox, option);
        painter.drawControl(QStyle::CE_ComboBoxLabel, option);
        const QSize iconSize(StyleTokens::Controls::kIconSize,
                             StyleTokens::Controls::kIconSize);
        const QRect arrowRect = QStyle::alignedRect(
            layoutDirection(), Qt::AlignCenter, iconSize, arrowSlot);
        m_arrow.paint(&painter, arrowRect, Qt::AlignCenter,
                      isEnabled() ? QIcon::Normal : QIcon::Disabled);
    }

private:
    QIcon m_arrow;
};

class ProjectSummaryLabel final : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this);
        const QRect textRect = contentsRect();
        const QString visible = fontMetrics().elidedText(
            text(), Qt::ElideRight, textRect.width());
        painter.drawItemText(textRect, Qt::AlignVCenter | Qt::AlignLeading,
                             palette(), isEnabled(), visible,
                             QPalette::WindowText);
    }
};

}  // namespace

Toolbar::Toolbar(QWidget* parent)
    : QWidget(parent) {
    setupUI();
}

void Toolbar::setupUI() {
    setObjectName(QStringLiteral("mainToolbar"));
    setAttribute(Qt::WA_StyledBackground);
    setFixedHeight(60);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 0, 12, 0);
    layout->setSpacing(StyleTokens::Spacing::kBase);

    auto* logo = new QLabel(this);
    logo->setObjectName(QStringLiteral("brandLogo"));
    logo->setFixedSize(32, 32);
    logo->setPixmap(UiAssets::logoMark(30));
    logo->setAlignment(Qt::AlignCenter);
    layout->addWidget(logo);

    auto* brandName = new QLabel(QStringLiteral("Nebulens"), this);
    brandName->setObjectName(QStringLiteral("brandName"));
    layout->addWidget(brandName);
    layout->addSpacing(6);

    auto* divider = new QFrame(this);
    divider->setObjectName(QStringLiteral("toolbarVerticalDivider"));
    divider->setFixedSize(1, 22);
    layout->addWidget(divider);

    auto* modeLabel = new QLabel(
        QCoreApplication::translate("Nebulens", "场景"), this);
    modeLabel->setObjectName(QStringLiteral("toolbarSceneLabel"));
    layout->addWidget(modeLabel);
    m_sceneCombo = new SceneComboBox(this);
    m_sceneCombo->setObjectName(QStringLiteral("toolbarSceneCombo"));
    m_sceneCombo->setMinimumWidth(156);
    m_sceneCombo->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_sceneCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_sceneCombo->setFocusPolicy(Qt::StrongFocus);
    m_sceneCombo->setCursor(Qt::PointingHandCursor);
    modeLabel->setBuddy(m_sceneCombo);
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "单张精修"),
                          static_cast<int>(ProcessingScene::SingleFrame));
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "银河星景"),
                          static_cast<int>(ProcessingScene::Nightscape));
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "深空天体"),
                          static_cast<int>(ProcessingScene::DeepSky));
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "天地分离"),
                          static_cast<int>(ProcessingScene::SkyGround));
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "星轨合成"),
                          static_cast<int>(ProcessingScene::StarTrail));
    m_sceneCombo->addItem(QCoreApplication::translate("Nebulens", "延时序列"),
                          static_cast<int>(ProcessingScene::Timelapse));
    connect(m_sceneCombo, &QComboBox::currentIndexChanged,
            this, [this](int index) {
                if (index < 0) return;
                emit sceneChanged(static_cast<ProcessingScene>(
                    m_sceneCombo->itemData(index).toInt()));
            });
    layout->addWidget(m_sceneCombo);
    layout->addSpacing(6);

    m_projectSummary = new ProjectSummaryLabel(
        QCoreApplication::translate("Nebulens", "拖入 RAW 开始"), this);
    m_projectSummary->setObjectName(QStringLiteral("toolbarProjectSummary"));
    m_projectSummary->setTextFormat(Qt::PlainText);
    m_projectSummary->setSizePolicy(QSizePolicy::Ignored,
                                    QSizePolicy::Preferred);
    layout->addWidget(m_projectSummary, 1);

    m_exportResultBtn = createActionButton(
        toolbarIcon(UiAssets::Glyph::Export, StyleTokens::Colors::kTextPrimary),
        tr("另存一份"), StyleTokens::Properties::kSecondaryButton);
    m_exportResultBtn->setObjectName(QStringLiteral("projectSaveCopyButton"));
    m_exportResultBtn->setToolTip(tr("导出当前处理结果"));
    connect(m_exportResultBtn, &QPushButton::clicked, this,
            &Toolbar::exportResultClicked);

    m_startProcessBtn = createActionButton(
        toolbarIcon(UiAssets::Glyph::Play, StyleTokens::Colors::kActionText),
        tr("处理并保存"), StyleTokens::Properties::kPrimary);
    m_startProcessBtn->setObjectName(QStringLiteral("projectProcessButton"));
    m_startProcessBtn->setToolTip(tr("使用当前参数处理并保存"));
    connect(m_startProcessBtn, &QPushButton::clicked, this,
            &Toolbar::startProcessClicked);
    layout->addWidget(m_exportResultBtn);
    layout->addWidget(m_startProcessBtn);

    m_overflowBtn = createIconButton(toolbarIcon(
        UiAssets::Glyph::More, StyleTokens::Colors::kTextSecondary), tr("更多"));
    connect(m_overflowBtn, &QPushButton::clicked, this,
            &Toolbar::showOverflowMenu);
    layout->addWidget(m_overflowBtn);

    m_overflowMenu = new QMenu(this);
    m_importFilesAction = m_overflowMenu->addAction(tr("导入 RAW 文件..."));
    m_importFolderAction = m_overflowMenu->addAction(tr("导入目录..."));
    m_overflowMenu->addSeparator();
    m_clearProjectAction = m_overflowMenu->addAction(tr("清空项目"));
    m_overflowMenu->addSeparator();
    m_settingsAction = m_overflowMenu->addAction(tr("设置"));
    m_checkUpdatesAction = m_overflowMenu->addAction(tr("检查更新"));
    m_shortcutsAction = m_overflowMenu->addAction(tr("快捷键"));
    m_overflowMenu->addSeparator();
    m_aboutAction = m_overflowMenu->addAction(tr("关于"));

    connect(m_importFilesAction, &QAction::triggered, this,
            &Toolbar::importFilesClicked);
    connect(m_importFolderAction, &QAction::triggered, this,
            &Toolbar::importFolderClicked);
    connect(m_clearProjectAction, &QAction::triggered, this,
            &Toolbar::clearProjectClicked);
    connect(m_settingsAction, &QAction::triggered, this,
            &Toolbar::settingsClicked);
    connect(m_checkUpdatesAction, &QAction::triggered, this,
            &Toolbar::checkUpdatesClicked);
    connect(m_shortcutsAction, &QAction::triggered, this,
            &Toolbar::shortcutsClicked);
    connect(m_aboutAction, &QAction::triggered, this,
            &Toolbar::aboutClicked);

    updateButtonStates();
}

QPushButton* Toolbar::createIconButton(const QIcon& icon,
                                       const QString& tooltip) {
    auto* button = new QPushButton(this);
    button->setIcon(icon);
    button->setIconSize(QSize(StyleTokens::Controls::kIconSize,
                              StyleTokens::Controls::kIconSize));
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setProperty(StyleTokens::Properties::kVariant,
                        StyleTokens::Properties::kIcon);
    button->setFixedSize(StyleTokens::Controls::kIconButtonSize,
                         StyleTokens::Controls::kIconButtonSize);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QPushButton* Toolbar::createActionButton(const QIcon& icon,
                                         const QString& text,
                                         const char* variant) {
    auto* button = new QPushButton(text, this);
    button->setIcon(icon);
    button->setIconSize(QSize(StyleTokens::Controls::kIconSize,
                              StyleTokens::Controls::kIconSize));
    button->setProperty(StyleTokens::Properties::kVariant, variant);
    button->setFixedHeight(StyleTokens::Controls::kCompactHeight);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

void Toolbar::enableProcess(bool enabled) {
    m_canProcess = enabled;
    updateButtonStates();
}

void Toolbar::enableExport(bool enabled) {
    m_canExport = enabled;
    updateButtonStates();
}

void Toolbar::setProcessing(bool processing) {
    m_processing = processing;
    if (processing) {
        m_startProcessBtn->setIcon(toolbarIcon(
            UiAssets::Glyph::Stop, StyleTokens::Colors::kTextPrimary));
        m_startProcessBtn->setToolTip(tr("取消当前处理任务"));
        setButtonVariant(m_startProcessBtn,
                         StyleTokens::Properties::kSecondaryButton);
        setProgress(0);
    } else {
        m_startProcessBtn->setText(tr("处理并保存"));
        m_startProcessBtn->setIcon(toolbarIcon(
            UiAssets::Glyph::Play, StyleTokens::Colors::kActionText));
        m_startProcessBtn->setToolTip(tr("使用当前参数处理并保存"));
        m_startProcessBtn->setAccessibleName(QString());
        setButtonVariant(m_startProcessBtn,
                         StyleTokens::Properties::kPrimary);
    }
    updateButtonStates();
}

void Toolbar::setProgress(int value) {
    if (!m_processing || !m_startProcessBtn) return;
    const int progress = std::clamp(value, 0, 100);
    m_startProcessBtn->setText(
        tr("取消处理 · %1%").arg(progress));
    m_startProcessBtn->setAccessibleName(
        tr("取消处理，当前进度 %1%").arg(progress));
}

void Toolbar::setProjectSummary(const QString& summary) {
    if (!m_projectSummary) return;
    m_projectSummary->setText(summary);
    m_projectSummary->setToolTip(summary);
}

void Toolbar::setScene(ProcessingScene scene) {
    if (!m_sceneCombo) return;
    const int index = m_sceneCombo->findData(static_cast<int>(scene));
    if (index < 0) return;
    const QSignalBlocker blocker(m_sceneCombo);
    m_sceneCombo->setCurrentIndex(index);
}

void Toolbar::updateButtonStates() {
    if (m_startProcessBtn) {
        // During processing this remains enabled and emits the same signal;
        // MainWindow owns cancellation and task lifetime.
        m_startProcessBtn->setEnabled(m_processing || m_canProcess);
    }
    if (m_exportResultBtn) {
        m_exportResultBtn->setEnabled(m_canExport && !m_processing);
    }
    if (m_sceneCombo) m_sceneCombo->setEnabled(!m_processing);
    if (m_importFilesAction) m_importFilesAction->setEnabled(!m_processing);
    if (m_importFolderAction) m_importFolderAction->setEnabled(!m_processing);
    if (m_clearProjectAction) {
        m_clearProjectAction->setEnabled(!m_processing);
    }
    if (m_settingsAction) m_settingsAction->setEnabled(!m_processing);
}

void Toolbar::showOverflowMenu() {
    if (!m_overflowMenu || !m_overflowBtn) return;

    const QSize menuSize = m_overflowMenu->sizeHint();
    const QPoint anchor = m_overflowBtn->mapToGlobal(
        QPoint(m_overflowBtn->width() - menuSize.width(),
               m_overflowBtn->height()));
    m_overflowMenu->popup(anchor);
}

void Toolbar::setButtonVariant(QPushButton* button, const char* variant) {
    if (!button) return;
    button->setProperty(StyleTokens::Properties::kVariant, variant);
    button->style()->unpolish(button);
    button->style()->polish(button);
    button->update();
}
