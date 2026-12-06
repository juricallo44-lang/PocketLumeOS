// Overlays — full-screen system overlays on lv_layer_sys(), above the lock
// screen and every app: the alarm (Snooze / Dismiss, pulsing ring, backlight
// forced to 100 %), the countdown-timer finish screen, and the incoming
// intercom or internet (SIP) call (Accept / Decline).
#pragma once
#include <stdint.h>

namespace Overlays {
void showAlarm(int alarmIdx, const char *label);
void showTimerDone();
void showIncomingCall(const uint8_t mac[6], const char *nick);
void showIncomingSip(const char *name, const char *address); // Accept/Decline go to SipService
void hideCall();                 // intercom caller hung up / ring timed out
void hideSipCall();              // SIP caller cancelled / answered elsewhere / timed out
void setLiveCallPill(bool visible, const char *name, uint32_t connectedMs, bool sip);
bool active();
void setOnCallAccepted(void (*cb)(bool sip));
void setOnPillTapped(void (*cb)(bool sip));
} // namespace Overlays
