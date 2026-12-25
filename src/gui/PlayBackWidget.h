#ifndef GUI_PLAYBACKWIDGET_H
#define GUI_PLAYBACKWIDGET_H

#include <vector>
#include <functional>
#include <QWidget>
#include <QPushButton>
#include <QSpinBox>
#include "gui/GUIResources.h"
#include "util/Signaler.h"

namespace gui {

class PlayBackWidget: public QWidget {
    Q_OBJECT
public:
    enum PushType {
        PushType_Play,
        PushType_Pause,
        PushType_Step,
        PushType_StepBack,
        PushType_Rewind,
        PushType_Loop,
        PushType_NoLoop,
        PushType_Fast
    };
    typedef std::function<void(PushType)> PushDelegate;

    PlayBackWidget(GUIResources& aResources, QWidget* aParent);

    void setPushDelegate(const PushDelegate& aDelegate);
    bool isLoopChecked();
    void checkLoop(bool checkStatus);
    void PlayPause();
    int constantWidth() const;
    void pushPauseButton();
    void setOnionSkinEnabled(bool aEnabled);
    void setZoomValue(int aValue);

    util::Signaler<void(bool)> onOnionSkinToggled;
    util::Signaler<void()> onOnionSkinSetupRequested;
    util::Signaler<void(int)> onZoomValueChanged;

private:
    QPushButton*
    createButton(const QString& aName, bool aIsCheckable, int aRow, int aColumn, const QString& aToolTip);
    GUIResources& mGUIResources;
    std::vector<QPushButton*> mButtons;
    QSpinBox* mZoomSpinBox;
    QPushButton* mOnionSkinButton;
    QPushButton* mOnionSkinSetupButton;
    PushDelegate mPushDelegate;
    void onThemeUpdated(theme::Theme&);
};

} // namespace gui

#endif // GUI_PLAYBACKWIDGET_H
