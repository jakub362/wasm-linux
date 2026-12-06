/*
    Notifications without sound, for builds without libcanberra (Wasm Linux
    has no audio output). KNotifications' popup and portal backends always
    use NotifyByAudio; this one plays nothing, and the notification itself
    is still shown.
*/

#include "notifybyaudio.h"

NotifyByAudio::NotifyByAudio(QObject *parent)
    : QObject(parent)
{
}

NotifyByAudio::~NotifyByAudio() = default;

void NotifyByAudio::notify(KNotification *, const KNotifyConfig &)
{
}

void NotifyByAudio::close(KNotification *)
{
}

void NotifyByAudio::finishCallback(uint32_t, int)
{
}
