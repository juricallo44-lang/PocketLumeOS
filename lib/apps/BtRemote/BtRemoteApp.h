#pragma once
#include "AppBase.h"

class BtRemoteApp : public AppBase {
public:
  AppId id() const override { return AppId::BtRemote; }
  const char *title() const override { return "BT Remote"; }
  void onCreate(lv_obj_t *root, const Intent &in) override;
  void onDestroy() override;

private:
  struct Impl;
  Impl *d = nullptr;
};
