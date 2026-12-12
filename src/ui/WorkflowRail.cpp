#include "WorkflowRail.h"

#include "StyleTokens.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFont>
#include <QLabel>
#include <QPainter>
#include <QPaintEvent>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr std::array<const char*, 6> kStageLabels{
    QT_TRANSLATE_NOOP("Nebulens", "素材"),
    QT_TRANSLATE_NOOP("Nebulens", "校准"),
    QT_TRANSLATE_NOOP("Nebulens", "对齐"),
    QT_TRANSLATE_NOOP("Nebulens", "合成"),
    QT_TRANSLATE_NOOP("Nebulens", "调整"),
    QT_TRANSLATE_NOOP("Nebulens", "输出")
};
constexpr int kRailInset = 6;

int stageIndex(WorkflowStage stage) {
    return std::clamp(static_cast<int>(stage), 0, 5);
}

} // namespace

class WorkflowStageButton final : public QAbstractButton {
public:
    WorkflowStageButton(WorkflowStage stage, QWidget* parent)
        : QAbstractButton(parent) {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFixedSize(StyleTokens::Layout::kWorkflowRailWidth - kRailInset * 2,
                     44);
        const QString label = QCoreApplication::translate(
            "Nebulens", kStageLabels[stageIndex(stage)]);
        setText(label);
        setAccessibleName(label);
        setToolTip(label);
    }

    void setComplete(bool complete) {
        if (m_complete == complete) return;
        m_complete = complete;
        update();
    }

    void setWarning(bool warning) {
        if (m_warning == warning) return;
        m_warning = warning;
        update();
    }

protected:
    void focusInEvent(QFocusEvent* event) override {
        m_keyboardFocus =
            event->reason() == Qt::TabFocusReason ||
            event->reason() == Qt::BacktabFocusReason ||
            event->reason() == Qt::ShortcutFocusReason;
        setProperty("keyboardFocusVisible", m_keyboardFocus);
        update();
        QAbstractButton::focusInEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override {
        m_keyboardFocus = false;
        setProperty("keyboardFocusVisible", false);
        update();
        QAbstractButton::focusOutEvent(event);
    }

    void enterEvent(QEnterEvent* event) override {
        m_hovered = true;
        update();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        m_hovered = false;
        update();
        QAbstractButton::leaveEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        using namespace StyleTokens::Colors;

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        constexpr int radius = StyleTokens::Radius::kMedium;

        if (isChecked() || isDown()) {
            painter.setBrush(fromHex(kBackgroundOverlay));
            painter.setPen(QPen(fromHex(kLineStrong), 1.0));
            painter.drawRoundedRect(body, radius, radius);
        } else if (m_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(fromHex(kBackgroundRaised));
            painter.drawRoundedRect(body, radius, radius);
        }

        if (isChecked()) {
            painter.setPen(QPen(fromHex(kAccent), 2.0, Qt::SolidLine,
                                Qt::RoundCap));
            painter.drawLine(QPointF(2.5, 10.5),
                             QPointF(2.5, height() - 10.5));
        }

        QFont label = font();
        label.setPixelSize(StyleTokens::Typography::kRailLabelSize);
        label.setWeight(QFont::Medium);
        painter.setFont(label);
        painter.setPen(fromHex(isChecked() ? kAccentStrong : kTextPrimary));
        painter.drawText(rect().adjusted(9, 0, -5, 0),
                         Qt::AlignLeading | Qt::AlignVCenter, text());

        QColor dot = fromHex(kTextDisabled);
        if (m_warning) {
            dot = fromHex(kWarning);
        } else if (m_complete) {
            dot = fromHex(kOk);
        } else if (isChecked()) {
            dot = fromHex(kAccentStrong);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(dot);
        painter.drawEllipse(QRectF(width() - 11.0, 6.0, 5.0, 5.0));

        if (hasFocus() && m_keyboardFocus) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(fromHex(kAccentStrong), 1.0));
            painter.drawRoundedRect(body, radius, radius);
        }
    }

private:
    bool m_hovered = false;
    bool m_complete = false;
    bool m_warning = false;
    bool m_keyboardFocus = false;
};

WorkflowRail::WorkflowRail(QWidget* parent) : QWidget(parent) {
    setupUi();
}

void WorkflowRail::setupUi() {
    setObjectName(QStringLiteral("workflowRail"));
    setAttribute(Qt::WA_StyledBackground);
    setFixedWidth(StyleTokens::Layout::kWorkflowRailWidth);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kRailInset, 15, kRailInset, 10);
    layout->setSpacing(StyleTokens::Spacing::kMicro);

    auto* kicker = new QLabel(
        QCoreApplication::translate("Nebulens", "工作流"), this);
    kicker->setObjectName(QStringLiteral("workflowHeading"));
    kicker->setContentsMargins(9, 0, 0, 0);
    kicker->setAlignment(Qt::AlignLeading | Qt::AlignVCenter);
    layout->addWidget(kicker);
    layout->addSpacing(5);

    for (int index = 0; index < static_cast<int>(m_buttons.size()); ++index) {
        const auto stage = static_cast<WorkflowStage>(index);
        auto* button = new WorkflowStageButton(stage, this);
        m_buttons[index] = button;
        connect(button, &QAbstractButton::clicked, this, [this, stage]() {
            setCurrentStage(stage, true);
        });
        layout->addWidget(button, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    setCurrentStage(m_currentStage);
}

WorkflowStageButton* WorkflowRail::buttonFor(WorkflowStage stage) const {
    return m_buttons[stageIndex(stage)];
}

void WorkflowRail::setCurrentStage(WorkflowStage stage, bool notify) {
    WorkflowStageButton* target = buttonFor(stage);
    if (!target || target->isHidden()) return;
    m_currentStage = stage;
    for (WorkflowStageButton* button : m_buttons) {
        if (button) button->setChecked(button == target);
    }
    if (notify) emit stageChanged(stage);
}

void WorkflowRail::setScene(ProcessingScene scene) {
    m_scene = scene;
    updateVisibility();
}

void WorkflowRail::updateVisibility() {
    const bool singleFrame = m_scene == ProcessingScene::SingleFrame;
    const bool starTrail = m_scene == ProcessingScene::StarTrail;
    const bool timelapse = m_scene == ProcessingScene::Timelapse;
    const bool sequence = starTrail || timelapse;
    buttonFor(WorkflowStage::Calibration)->setVisible(
        !singleFrame && !sequence);
    buttonFor(WorkflowStage::Alignment)->setVisible(
        !singleFrame && !sequence);
    buttonFor(WorkflowStage::Stacking)->setVisible(!singleFrame);
    buttonFor(WorkflowStage::Adjustment)->setVisible(!timelapse);
    if (singleFrame && (m_currentStage == WorkflowStage::Calibration ||
                        m_currentStage == WorkflowStage::Alignment ||
                        m_currentStage == WorkflowStage::Stacking)) {
        setCurrentStage(WorkflowStage::Adjustment, true);
    } else if (sequence &&
               (m_currentStage == WorkflowStage::Calibration ||
                m_currentStage == WorkflowStage::Alignment ||
                (timelapse &&
                 m_currentStage == WorkflowStage::Adjustment))) {
        setCurrentStage(WorkflowStage::Stacking, true);
    }
}

void WorkflowRail::setStageComplete(WorkflowStage stage, bool complete) {
    if (auto* button = buttonFor(stage)) button->setComplete(complete);
}

void WorkflowRail::setStageWarning(WorkflowStage stage, bool warning) {
    if (auto* button = buttonFor(stage)) button->setWarning(warning);
}
