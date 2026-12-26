#include "gui/PlayBackWidget.h"
#include <QFile>
#include <QSignalBlocker>
#include <QTextStream>
#include <functional>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QLineEdit>
#include <QEvent>
#include "ctrl/time/time_Scaler.h"
#include "XC.h"

namespace {
int kButtonSize = 28;
const int kButtonSpacing = 2;
const int kButtonMargin = 2;

class ZoomSpinBox: public QSpinBox {
public:
    explicit ZoomSpinBox(QWidget* aParent): QSpinBox(aParent), mWheelRemainder(0), mDragRemainder(0), mLastY(0) {
        lineEdit()->installEventFilter(this);
    }

protected:
    QString textFromValue(int aValue) const override {
        return QString::number(qRound(aValue * 100.0 / ctrl::time::Scaler::defaultZoomValue())) + "%";
    }

    int valueFromText(const QString& aText) const override {
        QString text = aText;
        text.remove('%');
        bool ok = false;
        const int percent = text.toInt(&ok);
        return ok ? qRound(percent * ctrl::time::Scaler::defaultZoomValue() / 100.0) : minimum();
    }

    bool eventFilter(QObject* aWatched, QEvent* aEvent) override {
        if (aWatched != lineEdit())
            return QSpinBox::eventFilter(aWatched, aEvent);

        if (aEvent->type() == QEvent::Wheel) {
            wheelEvent(static_cast<QWheelEvent*>(aEvent));
            return true;
        }
        if (aEvent->type() == QEvent::MouseButtonPress) {
            auto* mouseEvent = static_cast<QMouseEvent*>(aEvent);
            if (mouseEvent->button() == Qt::LeftButton) {
                mLastY = mouseEvent->pos().y();
                mDragRemainder = 0;
            } else if (mouseEvent->button() == Qt::RightButton) {
                showZoomMenu(mouseEvent->globalPos());
                return true;
            }
        } else if (aEvent->type() == QEvent::MouseMove) {
            auto* mouseEvent = static_cast<QMouseEvent*>(aEvent);
            if (mouseEvent->buttons() & Qt::LeftButton) {
                mDragRemainder += mLastY - mouseEvent->pos().y();
                mLastY = mouseEvent->pos().y();
                const int steps = mDragRemainder / 4;
                if (steps != 0) {
                    mDragRemainder -= steps * 4;
                    setValue(value() + steps);
                }
                return true;
            }
        } else if (aEvent->type() == QEvent::ContextMenu) {
            showZoomMenu(static_cast<QContextMenuEvent*>(aEvent)->globalPos());
            return true;
        }
        return QSpinBox::eventFilter(aWatched, aEvent);
    }

    void wheelEvent(QWheelEvent* aEvent) override {
        const QPoint delta = aEvent->angleDelta();
        const int angle = delta.y() != 0 ? delta.y() : delta.x();
        mWheelRemainder += angle;
        const int steps = mWheelRemainder / 120;
        if (steps != 0) {
            mWheelRemainder -= steps * 120;
            setValue(value() + steps);
        }
        aEvent->accept();
    }

    void mousePressEvent(QMouseEvent* aEvent) override {
        if (aEvent->button() == Qt::LeftButton) {
            mLastY = aEvent->pos().y();
            mDragRemainder = 0;
        }
        QSpinBox::mousePressEvent(aEvent);
    }

    void mouseMoveEvent(QMouseEvent* aEvent) override {
        if (aEvent->buttons() & Qt::LeftButton) {
            mDragRemainder += mLastY - aEvent->pos().y();
            mLastY = aEvent->pos().y();
            const int steps = mDragRemainder / 4;
            if (steps != 0) {
                mDragRemainder -= steps * 4;
                setValue(value() + steps);
            }
            aEvent->accept();
            return;
        }
        QSpinBox::mouseMoveEvent(aEvent);
    }

    void contextMenuEvent(QContextMenuEvent* aEvent) override {
        showZoomMenu(aEvent->globalPos());
    }

private:
    void showZoomMenu(const QPoint& aGlobalPos) {
        QMenu menu(this);
        QAction* zoomMin = menu.addAction(tr("Zoom Min"));
        QAction* zoomMax = menu.addAction(tr("Zoom Max"));
        QAction* restore = menu.addAction(tr("Restore"));
        QAction* selected = menu.exec(aGlobalPos);
        if (selected == zoomMin)
            setValue(minimum());
        else if (selected == restore)
            setValue(ctrl::time::Scaler::defaultZoomValue());
        else if (selected == zoomMax)
            setValue(maximum());
    }

    int mWheelRemainder;
    int mDragRemainder;
    int mLastY;
};
} // namespace

namespace gui {

PlayBackWidget::PlayBackWidget(GUIResources& aResources, QWidget* aParent):
    QWidget(aParent),
    mGUIResources(aResources),
    mButtons(),
    mZoomSpinBox(),
    mOnionSkinButton(),
    mOnionSkinSetupButton() {
    if (mGUIResources.getTheme().contains("high_dpi")) {
        kButtonSize = 36;
    }
    const int buttonBarWidth = 2 * kButtonSize + kButtonSpacing + kButtonMargin * 2;
    const int buttonBarHeight = 5 * kButtonSize + 4 * kButtonSpacing + kButtonMargin * 2;
    this->setGeometry(0, 0, buttonBarWidth, buttonBarHeight);
    this->setMinimumWidth(buttonBarWidth);
    this->setMinimumHeight(buttonBarHeight);

    mZoomSpinBox = new ZoomSpinBox(this);
    mZoomSpinBox->setObjectName("TimelineZoom");
    mZoomSpinBox->setRange(ctrl::time::Scaler::minimumZoomValue(), ctrl::time::Scaler::maximumZoomValue());
    mZoomSpinBox->setButtonSymbols(QAbstractSpinBox::NoButtons);
    mZoomSpinBox->setValue(ctrl::time::Scaler::defaultZoomValue());
    mZoomSpinBox->setAlignment(Qt::AlignCenter);
    mZoomSpinBox->setToolTip(tr("Timeline zoom percentage. Use the wheel or drag vertically."));
    mZoomSpinBox->setGeometry(
        kButtonMargin, kButtonMargin, 2 * kButtonSize + kButtonSpacing, kButtonSize
    );
    connect(mZoomSpinBox, static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged), this,
            [this](int aValue) { onZoomValueChanged(aValue); });

    mButtons.push_back(createButton("rewind", false, 1, 0, tr("Return to initial frame")));
    mButtons.push_back(createButton("stepback", false, 2, 0, tr("One frame back")));
    mButtons.push_back(createButton("play", true, 3, 0, tr("Play")));
    mButtons.push_back(createButton("step", false, 2, 1, tr("One frame forward")));
    mButtons.push_back(createButton("fast", false, 1, 1, tr("Advance to final frame")));
    mButtons.push_back(createButton("loop", true, 3, 1, tr("Loop")));
    mOnionSkinButton = createButton("animation", true, 4, 0, tr("Toggle onionskin"));
    mOnionSkinSetupButton = new QPushButton(this);
    mOnionSkinSetupButton->setObjectName("OnionSetup");
    mOnionSkinSetupButton->setIcon(mGUIResources.icon("OnionSetup"));
    mOnionSkinSetupButton->setIconSize(QSize(kButtonSize, kButtonSize));
    mOnionSkinSetupButton->setToolTip(tr("Onionskin setup"));
    mOnionSkinSetupButton->setFocusPolicy(Qt::NoFocus);
    mOnionSkinSetupButton->setGeometry(
        kButtonMargin + (kButtonSize + kButtonSpacing), kButtonMargin + 4 * (kButtonSize + kButtonSpacing),
        kButtonSize, kButtonSize
    );
    connect(mOnionSkinButton, &QPushButton::toggled, this, [this](bool aEnabled) {
        onOnionSkinToggled(aEnabled);
    });
    connect(mOnionSkinSetupButton, &QPushButton::clicked, this, [this]() { onOnionSkinSetupRequested(); });

    mGUIResources.onThemeChanged.connect(this, &PlayBackWidget::onThemeUpdated);
}

void PlayBackWidget::setPushDelegate(const PushDelegate& aDelegate) {
    PlayBackWidget* owner = this;
    mPushDelegate = aDelegate;

    this->connect(mButtons.at(2), &QPushButton::pressed, [=]() {
        const bool isChecked = owner->mButtons.at(2)->isChecked();
        const char* name = isChecked ? "play" : "pause";
        owner->mButtons.at(2)->setIcon(owner->mGUIResources.icon(name));
        owner->mButtons.at(2)->setToolTip(isChecked ? tr("Play") : tr("Pause"));
        owner->mPushDelegate(isChecked ? PushType_Pause : PushType_Play);
    });
    this->connect(mButtons.at(5), &QPushButton::pressed, [=]() {
        const bool isChecked = owner->mButtons.at(5)->isChecked();
        owner->mPushDelegate(isChecked ? PushType_NoLoop : PushType_Loop);
    });

    this->connect(mButtons.at(0), &QPushButton::pressed, [=]() { owner->mPushDelegate(PushType_Rewind); });
    this->connect(mButtons.at(1), &QPushButton::pressed, [=]() { owner->mPushDelegate(PushType_StepBack); });
    this->connect(mButtons.at(3), &QPushButton::pressed, [=]() { owner->mPushDelegate(PushType_Step); });
    this->connect(mButtons.at(4), &QPushButton::pressed, [=]() { owner->mPushDelegate(PushType_Fast); });
}

bool PlayBackWidget::isLoopChecked() {
    PlayBackWidget* owner = this;
    bool isChecked = owner->mButtons.at(5)->isChecked();
    return isChecked;
}

void PlayBackWidget::checkLoop(bool checkStatus) {
    PlayBackWidget* owner = this;
    owner->mButtons.at(5)->setChecked(checkStatus);
}

void PlayBackWidget::PlayPause() {
    PlayBackWidget* owner = this;
    bool isChecked = owner->mButtons.at(2)->isChecked(
    ); // There are no functions currently available to check for playback, this'll do for now
    if (!isChecked) {
        auto name = "pause";
        owner->mButtons.at(2)->setIcon(owner->mGUIResources.icon(name));
        owner->mButtons.at(2)->setToolTip(tr("Pause"));
        owner->mPushDelegate(PushType_Play);
        owner->mButtons.at(2)->setChecked(true);
    } else {
        auto name = "play";
        owner->mButtons.at(2)->setIcon(owner->mGUIResources.icon(name));
        owner->mButtons.at(2)->setToolTip(tr("Play"));
        owner->mPushDelegate(PushType_Pause);
        owner->mButtons.at(2)->setChecked(false);
    }
}

int PlayBackWidget::constantWidth() const { return 2 * kButtonSize + kButtonSpacing + 10; }

void PlayBackWidget::pushPauseButton() {
    QPushButton* button = mButtons.at(2);
    if (button->isChecked()) {
        button->setIcon(mGUIResources.icon("play"));
        button->setChecked(false);
        mPushDelegate(PushType_Pause);
    }
}

void PlayBackWidget::setOnionSkinEnabled(bool aEnabled) {
    const QSignalBlocker blocker(mOnionSkinButton);
    mOnionSkinButton->setChecked(aEnabled);
}

void PlayBackWidget::setZoomValue(int aValue) {
    const QSignalBlocker blocker(mZoomSpinBox);
    mZoomSpinBox->setValue(aValue);
}

QPushButton*
PlayBackWidget::createButton(
    const QString& aName, bool aIsCheckable, int aRow, int aColumn, const QString& aToolTip
) {
    QPushButton* button = new QPushButton(this);
    XC_PTR_ASSERT(button);
    button->setObjectName(aName);
    button->setIcon(mGUIResources.icon(aName));
    button->setIconSize(QSize(kButtonSize, kButtonSize));
    button->setCheckable(aIsCheckable);
    button->setToolTip(aToolTip);
    button->setFocusPolicy(Qt::NoFocus);
    const int x = kButtonMargin + aColumn * (kButtonSize + kButtonSpacing);
    const int y = kButtonMargin + aRow * (kButtonSize + kButtonSpacing);
    button->setGeometry(x, y, kButtonSize, kButtonSize);
    return button;
}

void PlayBackWidget::onThemeUpdated(theme::Theme& aTheme) {
    QFile stylesheet(aTheme.path() + "/stylesheet/playbackwidget.ssa");
    if (stylesheet.open(QIODevice::ReadOnly | QIODevice::Text)) {
        this->setStyleSheet(QTextStream(&stylesheet).readAll());
    }

    if (mButtons.size() > 0) {
        for (auto button : mButtons) {
            button->setIcon(mGUIResources.icon(button->objectName()));
        }
    }
    mOnionSkinButton->setIcon(mGUIResources.icon("animation"));
    mOnionSkinSetupButton->setIcon(mGUIResources.icon("OnionSetup"));
}

} // namespace gui
