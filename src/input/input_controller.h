#pragma once
#include "../config/hardware_config.h"
#if HAS_TOUCH
#include "touch_controls.h"
#endif

class InputController {
public:
  static InputController& instance();

  void begin();
  void loop();
#if HAS_TOUCH
  bool postTouch(TouchControls::Command command);
#endif

private:
  InputController() = default;
};
