// The Touch bindings in Viewer::bind (quest.cpp), polled together on focused frames that render.
#pragma once
#include <openxr/openxr.h>
#include "controller_input.h"

// A failed query invalidates the whole sample, including earlier buttons.
// Require a new neutral observation before accepting each control again.
inline int pollController(ControllerInput &controller, bool &inputFocused, XrSession session, XrActionSet actions,
                          const XrAction (&buttons)[5], XrAction stick) {
  auto cancel = [&] {
    controller.cancel();
    return 0;
  };
  if (!inputFocused) return cancel();
  XrActiveActionSet active{actions, XR_NULL_PATH};
  XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
  sync.countActiveActionSets = 1;
  sync.activeActionSets = &active;
  // The system menu can take focus between xrPollEvent and xrSyncActions.
  // Suppress hand gestures in this frame too, even if joints remain visible.
  const XrResult result = xrSyncActions(session, &sync);
  if (result == XR_SESSION_NOT_FOCUSED) inputFocused = false;
  if (result != XR_SUCCESS) return cancel();
  unsigned available = 0, down = 0;
  XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
  for (int i = 0; i < 5; ++i) {
    get.action = buttons[i];
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    if (xrGetActionStateBoolean(session, &get, &state) != XR_SUCCESS) return cancel();
    if (state.isActive) available |= 1u << i;
    if (state.isActive && state.currentState) down |= 1u << i;
  }
  get.action = stick;
  XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
  if (xrGetActionStateVector2f(session, &get, &state) != XR_SUCCESS) return cancel();
  return controller.sample(available, down, state.isActive, state.currentState.x, state.currentState.y);
}
