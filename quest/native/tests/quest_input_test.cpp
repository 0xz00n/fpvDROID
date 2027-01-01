// Uses the OpenXR types with local input samples. No loader or session needed.
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

static int failed;
#define CHECK(test)                                                                                                    \
  do {                                                                                                                 \
    if (!(test)) {                                                                                                     \
      std::fprintf(stderr, "line %d: %s\n", __LINE__, #test);                                                          \
      ++failed;                                                                                                        \
    }                                                                                                                  \
  } while (0)

// Poll order: sync, five buttons, then stick. Even the last query can
// invalidate a Record press that was already returned by the runtime.
static int query, failAt;
static bool held;
static XrResult xrSyncActions(XrSession, const XrActionsSyncInfo *) {
  return query++ == failAt ? XR_SESSION_NOT_FOCUSED : XR_SUCCESS;
}
static XrResult xrGetActionStateBoolean(XrSession, const XrActionStateGetInfo *, XrActionStateBoolean *out) {
  out->isActive = true;
  out->currentState = held && query == 4;
  return query++ == failAt ? XR_ERROR_RUNTIME_FAILURE : XR_SUCCESS;
}
static XrResult xrGetActionStateVector2f(XrSession, const XrActionStateGetInfo *, XrActionStateVector2f *out) {
  out->isActive = true;
  out->currentState.x = held ? 1.f : 0.f;
  return query++ == failAt ? XR_ERROR_RUNTIME_FAILURE : XR_SUCCESS;
}
#include "../quest/controller_actions.h"

static void controllerFailures() {
  ControllerInput input;
  XrAction buttons[5]{};
  auto poll = [&](bool down, int error = -1) {
    held = down;
    query = 0;
    failAt = error;
    bool focused = true;
    const int keys = pollController(input, focused, XR_NULL_HANDLE, XR_NULL_HANDLE, buttons, XR_NULL_HANDLE);
    CHECK(focused == (error != 0));
    return keys;
  };
  for (int error = 0; error <= 6; ++error) {
    CHECK(poll(false) == 0);
    CHECK(poll(true, error) == 0);
    CHECK(query == error + 1);
    CHECK(poll(true) == 0);
    CHECK(poll(false) == 0);
    CHECK(poll(true) == (8 | 32));
    CHECK(poll(true) == 0);
  }
  CHECK(input.sample(17, 0, true, 0, 0) == 0);
  CHECK(input.sample(17, 16, true, 0, 0) == 16);
  CHECK(input.sample(17, 17, true, 1, 0) == 0);
  CHECK(input.sample(17, 1, true, 1, 0) == 0);
  CHECK(input.sample(16, 0, true, 0, 0) == 0);
  CHECK(input.sample(16, 0, true, 1, 0) == 32);
}

// HandInput::init is unused. Inject the locate function directly.
template<class T> static T proc(XrInstance, const char *) { return nullptr; }
#include "../quest/window_placement.h"
#include "../quest/hand_input.h"

static void recenterAfterTrackingLoss() {
  constexpr auto position = XR_SPACE_LOCATION_POSITION_VALID_BIT;
  constexpr auto orientation = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
  constexpr auto both = position | orientation;
  Recenter recenter;
  auto frame = [&](XrSpaceLocationFlags flags, int input, bool place, int output, bool focused = true) {
    CHECK(recenter.update(flags, focused, input) == place);
    CHECK(input == output);
  };
  // Startup and reference space changes place silently, once the pose is complete.
  frame(position, 4, false, 4);
  frame(both, 0, true, 0);
  frame(both, 0, false, 0);
  recenter.pending = true;
  frame(orientation, 0, false, 0);
  frame(both, 0, true, 0);

  // A stick edge survives missing position or orientation. Other actions keep their own frame.
  frame(0, 16 | 8, false, 8);
  frame(position, 0, false, 0);
  frame(orientation, 32, false, 32);
  frame(both, 2, true, 2);
  frame(position, 0, false, 0);
  frame(both, 0, false, 16);
  frame(both, 0, false, 0);
  frame(both, 16, true, 16);
  // A plus stick click must not become a standalone confirmation while the pose is missing.
  frame(position, 16 | 1, false, 0);
  frame(both, 0, true, 16);
  // A tilted click must not step the selected channel.
  frame(both, 16 | 32, true, 16);
  frame(orientation, 16 | 64, false, 0);
  frame(both, 0, true, 16);

  // The panel requests placement after the frame callback. Confirm only when focused.
  recenter.request();
  frame(position, 0, false, 0);
  frame(both, 0, true, 0, false);
  frame(both, 0, false, 16);
  recenter.request();
  recenter = {};  // Session stopped before the next pose.
  frame(both, 0, true, 0);
}

static float gap, x, y, z, palmY;
static XrVector3f aimOrigin;
static bool aimValid, pinch, tracked, palmTracked, locateFailed;
static XrResult XRAPI_CALL locate(XrHandTrackerEXT, const XrHandJointsLocateInfoEXT *, XrHandJointLocationsEXT *out) {
  if (locateFailed) return XR_ERROR_RUNTIME_FAILURE;
  out->isActive = true;
  auto &index = out->jointLocations[XR_HAND_JOINT_INDEX_TIP_EXT];
  auto &thumb = out->jointLocations[XR_HAND_JOINT_THUMB_TIP_EXT];
  auto &palm = out->jointLocations[XR_HAND_JOINT_PALM_EXT];
  index.locationFlags = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
  thumb.locationFlags = tracked ? index.locationFlags : XR_SPACE_LOCATION_POSITION_VALID_BIT;
  palm.locationFlags = palmTracked ? index.locationFlags : XR_SPACE_LOCATION_POSITION_VALID_BIT;
  palm.pose.position.y = palmY;
  index.pose.position = {x, y, z};
  thumb.pose.position = {x + gap, y, z};
  auto *aim = static_cast<XrHandTrackingAimStateFB *>(out->next);
  aim->aimPose = {{0, 0, 0, 1}, aimOrigin};
  if (aimValid) aim->status |= XR_HAND_TRACKING_AIM_VALID_BIT_FB;
  if (pinch) aim->status |= XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB;
  aim->pinchStrengthIndex = pinch ? 1.f : 0.f;
  return XR_SUCCESS;
}

struct Gesture {
  HandInput hand;
  XrPosef panel{{0, 0, 0, 1}, {}};
  XrVector3f head{0, 0, 2};
  XrTime time = 0;
  explicit Gesture(float depth) {
    hand.tracker[0] = (XrHandTrackerEXT)1;
    hand.locate = locate;
    aimOrigin = {0, 0, 1};
    x = y = palmY = 0;
    z = depth;
    gap = .045f;
    aimValid = tracked = palmTracked = true;
    locateFailed = pinch = false;
  }
  bool point(int ms = 8, bool focused = true) {
    time += ms * 1000000LL;
    return hand.sample(XR_NULL_HANDLE, time, panel, 1, focused, head);
  }
  bool step(float separation, bool flag, bool focused = true) {
    gap = separation;
    pinch = flag;
    point(8, focused);
    return hand.activate;
  }
};

static void fullscreenPointer() {
  Gesture g(.5f);
  for (bool narrow : {false, true}) {
    g.hand.narrow = narrow;
    CHECK(g.point() && g.hand.rayActive && !g.hand.onBar(g.hand.u, g.hand.v));
    XrCompositionLayerQuad cursor{XR_TYPE_COMPOSITION_LAYER_QUAD};
    CHECK(g.hand.position(cursor, g.panel, g.hand.width(1)));
    CHECK(cursor.pose.position.x == 0 && cursor.pose.position.y == 0);
    aimValid = false;
    CHECK(!g.point() && !g.hand.rayActive);
    aimValid = true;
    CHECK(g.point() && g.hand.rayActive);
    // An aim on the left edge of Watch misses the fitted picture in the next frame.
    g.hand.u = 100.f / 1600;
    g.hand.v = 720.f / 900;
    CHECK(g.hand.position(cursor, g.panel, g.hand.width(1)) == !narrow);
    g.hand.u = .5f;
    g.hand.v = g.hand.bar;
    CHECK(g.hand.position(cursor, g.panel, g.hand.width(1)));
  }
}

static void palmHeight() {
  Gesture g(.5f);
  auto &h = g.hand;
  CHECK(!h.thresholdCm && h.delayMs == 150 && h.marginCm == 5 && h.heightMm == -10000);
  g.head.y = 1.6f;
  palmY = 1.25f;
  CHECK(g.point() && h.heightMm == 350);
  palmY = 1.723f;
  aimValid = false;
  CHECK(!g.point() && h.heightMm == -123 && h.tracked[0]);
  aimValid = true;
  palmTracked = false;
  CHECK(g.point() && h.heightMm == -10000);  // With filtering off the ray needs no palm.
  palmTracked = true;
  CHECK(!g.point(8, false) && h.heightMm == -10000 && h.tracked[0]);
  CHECK(g.point() && h.heightMm == -123);
  locateFailed = true;
  CHECK(!g.point() && h.heightMm == -10000 && !h.tracked[0]);
}

static void raiseToAim() {
  Gesture g(.5f);
  auto &h = g.hand;
  h.thresholdCm = 30;
  palmY = -.300f;
  CHECK(!g.point() && !h.rayActive && h.tracked[0]);
  CHECK(!g.point(100));
  palmY = -.301f;  // No margin until the full delay has elapsed.
  CHECK(!g.point(50));
  palmY = -.300f;
  CHECK(!g.point() && !g.point(100) && !g.point(49));
  CHECK(g.point(1) && h.rayActive);
  palmY = -.350f;
  CHECK(g.point() && h.rayActive);
  palmY = -.351f;
  CHECK(!g.point() && !h.rayActive && !h.pinchArmed);
  palmY = -.320f;
  CHECK(!g.point());

  // A pinch raised from below the threshold cannot take hold, even if the aim flag lags.
  CHECK(!g.step(.012f, true));
  palmY = 0;
  CHECK(!g.point(100) && !g.point(100) && h.captured < 0);
  CHECK(!g.step(.012f, false) && !h.rayActive);
  CHECK(!g.step(.045f, false) && !g.point(100));
  CHECK(!g.step(.012f, true) && !h.rayActive && h.captured < 0);
  CHECK(!g.step(.045f, false) && !g.point(100) && g.point(50));
  CHECK(!g.step(.012f, true) && h.captured == 0);
  CHECK(g.step(.045f, false) && h.captured < 0);
}

static void resetRemoteAim() {
  Gesture g(.5f);
  auto &h = g.hand;
  h.thresholdCm = 15;
  h.delayMs = 20;
  h.marginCm = 0;
  CHECK(!g.point() && g.point(20));
  auto rearm = [&] {
    CHECK(!h.rayActive && !h.pinchArmed && h.captured < 0);
    CHECK(!g.step(.012f, true) && !h.rayActive && h.captured < 0);
    CHECK(!g.step(.045f, false) && !g.point(h.delayMs - 1) && g.point(1));
  };
  palmTracked = false;
  CHECK(!g.point() && h.tracked[0] && h.heightMm == -10000);
  palmTracked = true;
  rearm();
  tracked = false;
  CHECK(!g.point() && h.tracked[0]);
  tracked = true;
  rearm();
  aimValid = false;
  CHECK(!g.point());
  aimValid = true;
  rearm();
  aimOrigin.x = 2;
  CHECK(!g.point());
  aimOrigin.x = -.45f * h.width(1);
  rearm();
  // Watch changes the crop between sample and submission. Returning to the centre
  // already pinched must not reuse the open hand from the now hidden edge.
  h.narrow = true;
  XrCompositionLayerQuad cursor{XR_TYPE_COMPOSITION_LAYER_QUAD};
  CHECK(!h.position(cursor, g.panel, h.width(1)));
  aimOrigin.x = 0;
  aimOrigin.y = (.5f - h.bar) * h.width(1) * 9 / 16;
  rearm();
  CHECK(h.onBar(h.u, h.v));
  CHECK(!g.point(8, false));
  rearm();
  CHECK(!g.point(101));  // A sample gap also invalidates the previous opening.
  rearm();
  h.tracker[1] = (XrHandTrackerEXT)2;
  h.selectHand(true);
  CHECK(h.heightMm == -10000);
  rearm();
  CHECK(h.tracked[1] && !h.tracked[0]);
  h.thresholdCm = 80;
  CHECK(!g.point());
  rearm();
  h.marginCm = 15;
  CHECK(!g.point());
  rearm();
  h.delayMs = 50;
  CHECK(!g.point());
  rearm();
  h.delayMs = 500;
  CHECK(!g.point());
  for (int i = 0; i < 4; ++i) CHECK(!g.point(100));
  CHECK(!g.point(99) && g.point(1));
}

static void remoteGrabTransitions() {
  Gesture g(.5f);
  auto &h = g.hand;
  h.thresholdCm = 30;
  h.delayMs = 0;
  aimOrigin.y = (.5f - h.bar) * h.width(1) * 9 / 16;
  CHECK(g.point() && !g.step(.012f, true) && h.captured == 0);
  CHECK(!g.step(.026f, false) && !g.step(.026f, false) && h.captured == 0);
  CHECK(!g.step(.012f, true) && h.captured == 0);
  x = .04f;
  CHECK(g.point() && h.moving);
  palmY = -.4f;
  x = .08f;
  CHECK(!g.point() && !h.rayActive && h.captured == 0 && h.moving);
  palmY = 0;
  CHECK(!g.point() && h.captured == 0 && h.moving);
  CHECK(!g.step(.045f, false) && h.captured < 0);
  CHECK(g.point() && !g.step(.012f, true) && h.captured == 0);
  h.thresholdCm = 0;
  CHECK(!g.step(.012f, true) && h.captured < 0);
  CHECK(!g.step(.045f, false) && h.rayActive);
  h.thresholdCm = 30;
  CHECK(!g.step(.012f, true) && h.captured < 0 && !h.rayActive);
  CHECK(!g.step(.045f, false) && h.rayActive);
  CHECK(!g.step(.012f, true) && h.captured == 0);
  palmTracked = false;
  CHECK(!g.step(.045f, false) && h.captured < 0 && !h.rayActive);
}

static void remoteGrabAcrossGap() {
  Gesture g(.5f);
  auto &h = g.hand;
  h.thresholdCm = 30;
  h.delayMs = 20;
  // Aim along -Z at a row of the current panel, even after the grab moves it.
  auto aimAt = [&](float row) {
    const auto offset = h.rotate(g.panel.orientation, {0, (.5f - row) * h.width(1) * 9 / 16, 0});
    aimOrigin = h.addScaled(g.panel.position, offset, 1);
    aimOrigin.z += 1;
  };

  // A short excursion from a clickable row stays within click slop. The miss alone cancels it.
  aimAt(.995f);
  CHECK(!g.point() && g.point(20));
  CHECK(!g.step(.012f, true) && h.captured == 0);
  aimAt(1.006f);
  CHECK(!g.point() && h.captured == 0 && h.swept && !h.moving);
  aimAt(.995f);
  CHECK(!g.point() && h.captured == 0 && !h.rayActive);
  CHECK(!g.step(.045f, false) && h.captured < 0 && !h.activate);

  aimAt(1.02f);
  CHECK(!g.point() && !g.point(19) && g.point(1) && h.onBar(h.u, h.v));
  CHECK(!g.step(.012f, true) && h.captured == 0);
  x = .04f;
  CHECK(g.point() && h.moving);
  aimAt(1.006f);
  CHECK(!g.point() && !h.rayActive && h.captured == 0 && h.moving && h.last == g.time);
  aimAt(.95f);
  CHECK(!g.point() && h.captured == 0 && h.moving && h.last == g.time);
  CHECK(!g.step(.045f, false) && h.captured < 0 && !h.moving);
  aimAt(.5f);
  CHECK(!g.point() && !g.point(19) && g.point(1));
}

static void lowDirectInput() {
  Gesture g(.05f);
  auto &h = g.hand;
  h.thresholdCm = 15;
  palmY = -.6f;
  aimValid = false;
  CHECK(g.point() && !h.rayActive);
  z = .004f;
  CHECK(g.step(.045f, false));
  z = .05f;
  CHECK(g.point() && !h.rayActive);
  CHECK(!g.step(.012f, false) && h.captured == 0 && h.direct);
  CHECK(g.step(.045f, false));
  // Leaving direct range while closing must not turn an armed touch into a remote grab.
  CHECK(g.point());
  z = .5f;
  aimValid = true;
  palmY = 0;
  CHECK(!g.step(.012f, true) && !h.rayActive && h.captured < 0);
}

static void pinchRelease(float depth) {
  Gesture g(depth);
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  CHECK(g.hand.direct == (depth < .09f));
  CHECK(!g.step(.012f, false) && g.hand.captured == 0);
  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  CHECK(!g.step(.025f, false) && g.hand.captured == 0);
  CHECK(g.step(.045f, false) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false));

  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  tracked = false;
  CHECK(!g.step(.012f, false) && g.hand.captured < 0);
  tracked = true;
  CHECK(!g.step(.012f, true) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  CHECK(g.step(.045f, false));

  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  locateFailed = true;
  CHECK(!g.step(.045f, false) && g.hand.captured < 0);
  locateFailed = false;
  CHECK(!g.step(.012f, true) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false));
}

// The release coincides with opening the system menu, before the focus event reaches the viewer.
static void focusLostOnRelease() {
  Gesture g(.5f);
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  ControllerInput input;
  XrAction buttons[5]{};
  bool focused = true;
  query = failAt = 0;
  CHECK(pollController(input, focused, XR_NULL_HANDLE, XR_NULL_HANDLE, buttons, XR_NULL_HANDLE) == 0);
  CHECK(!g.step(.045f, false, focused) && g.hand.captured < 0);
  CHECK(g.hand.tracked[0] && !g.hand.pinchArmed);
  CHECK(!g.step(.012f, true) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && g.hand.captured == 0);
  CHECK(g.step(.045f, false));
}

static void switchHands() {
  Gesture g(.05f);
  auto &hand = g.hand;
  CHECK(!hand.availableHand(true));  // Only the right tracker was created.
  hand.tracker[1] = (XrHandTrackerEXT)2;
  CHECK(hand.availableHand(true));

  // A touch armed by one hand must not fire as the other hand appears at the panel.
  CHECK(!g.step(.045f, false));
  const auto generation = hand.poseGeneration;
  hand.selectHand(true);
  CHECK(hand.poseGeneration != generation && !hand.tracked[0] && !hand.tracked[1]);
  z = .004f;
  CHECK(!g.step(.045f, false) && !hand.tracked[0] && hand.tracked[1]);
  z = .05f;
  CHECK(!g.step(.045f, false));
  z = .004f;
  CHECK(g.step(.045f, false));

  // Switching back during a ray grab also invalidates the last released hand layer.
  z = .5f;
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && hand.captured == 1 && hand.rayActive);
  const auto left = hand.poseGeneration;
  hand.selectHand(false);
  CHECK(hand.poseGeneration != left && hand.captured < 0 && !hand.rayActive);
  CHECK(!g.step(.012f, true) && hand.captured < 0 && hand.tracked[0] && !hand.tracked[1]);
  CHECK(!g.step(.045f, false));
  CHECK(!g.step(.012f, true) && hand.captured == 0);
  CHECK(g.step(.045f, false));
}

static void livePointerAndRelease(bool near, bool filter) {
  Gesture g(near ? .05f : .5f);
  auto &h = g.hand;
  h.thresholdCm = filter ? 35 : 0;
  h.delayMs = 0;
  CHECK(g.point() && !g.step(.012f, true) && h.captured == 0);
  const float down = h.u;
  x = aimOrigin.x = .014f;
  CHECK(g.point() && h.u > down && !h.moving);
  // One dropped pinch flag or tracking the fingertips still together is not a release.
  CHECK(!g.step(.026f, false) && h.captured == 0);
  CHECK(!g.step(.012f, true) && h.captured == 0);
  CHECK(!g.step(.012f, false) && !g.step(.012f, false) && h.captured == 0);
  // A relaxed, partial opening should complete the first click and arm the next.
  CHECK(!g.step(.026f, false) && h.captured == 0);
  CHECK(g.step(.026f, false) && h.captured < 0);
  CHECK(!g.step(.026f, false) && h.captured < 0);
  // The runtime signal flickers while the tips remain apart. Do not count a second pinch.
  CHECK(!g.step(.026f, true) && h.captured < 0);
  CHECK(!g.step(.026f, false) && !g.step(.026f, false) && h.captured < 0);
  CHECK(!g.step(.012f, true) && h.captured == 0);
  CHECK(g.step(.045f, false) && h.captured < 0);

  CHECK(!g.step(.012f, true) && h.captured == 0);
  x = aimOrigin.x = .2f;
  CHECK(g.point() && h.swept && !h.moving);
  const float cancelled = h.u;
  x = aimOrigin.x = .3f;
  CHECK(g.point() && h.u > cancelled);
  x = aimOrigin.x = .014f;
  CHECK(!g.step(.045f, false) && h.captured < 0);
}

static void interruptedOpening() {
  Gesture g(.5f);
  CHECK(g.point() && !g.step(.012f, true));
  CHECK(!g.step(.026f, false) && g.hand.opening);
  tracked = false;
  CHECK(!g.step(.026f, false) && !g.hand.opening && g.hand.captured < 0);
  tracked = true;
  CHECK(!g.step(.026f, false) && !g.step(.012f, true) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false) && !g.step(.012f, true) && g.hand.captured == 0);
  CHECK(!g.step(.026f, false) && g.step(.026f, false));
  aimOrigin.x = 3.f;
  CHECK(!g.step(.023f, true) && !g.hand.pinchArmed);
  aimOrigin.x = 0;
  CHECK(!g.step(.012f, true) && g.hand.captured < 0);
  CHECK(!g.step(.045f, false));
}

static void panelPinchesStayPut(bool near, bool filter) {
  Gesture g(near ? .05f : .5f);
  auto &h = g.hand;
  h.thresholdCm = filter ? 35 : 0;
  h.delayMs = 0;
  // Moving the hand while the ray stays on a control must not move the window.
  CHECK(g.point() && !g.step(.012f, true) && h.direct == near);
  x = .05f;
  CHECK(g.point() && !h.moving);
  x = 0;
  CHECK(g.point() && !h.moving);
  CHECK(g.step(.045f, false) == !near);

  // Sweeping from a control onto the handle neither grabs nor clicks, even on returning.
  CHECK(g.point() && !g.step(.012f, true) && h.captured == 0);
  y = aimOrigin.y = (.5f - h.bar) * h.width(1) * 9 / 16;
  for (int i = 0; i < 4; ++i) {
    g.point(60);
    CHECK(!h.moving && h.captured == 0);
  }
  y = aimOrigin.y = 0;
  CHECK(!g.step(.045f, false) && h.captured < 0);
  CHECK(g.panel.position.x == 0 && g.panel.position.y == 0 && g.panel.position.z == 0);
  CHECK(g.panel.orientation.w == 1 && h.depth == 2);
}

static void shortHandleCrossing(bool near) {
  Gesture g(near ? .05f : .5f);
  auto &h = g.hand;
  h.depth = near ? .5f : 2.f;
  auto point = [&](int row) {
    y = aimOrigin.y = (450 - row) * h.width(1) / 1600;
  };
  // These samples straddle the gap but are within both the 40 px ray tolerance
  // and (at arm's length) the direct movement tolerance.
  point(873);
  CHECK(g.point() && !g.step(.012f, true) && h.direct == near && h.captured == 0);
  point(912);
  CHECK(g.point() && !h.moving);
  point(873);
  CHECK(!g.step(.045f, false) && h.captured < 0);
}

static void dragAndTouch() {
  Gesture near(.05f);
  aimValid = false;
  CHECK(!near.step(.045f, false));
  CHECK(!near.step(.012f, false) && near.hand.captured == 0);
  aimValid = true;
  CHECK(!near.step(.012f, false) && near.hand.captured == 0);
  CHECK(near.step(.045f, false));

  Gesture drag(.05f);
  y = (.5f - drag.hand.bar) * drag.hand.width(1) * 9 / 16;
  CHECK(!drag.step(.045f, false));
  CHECK(!drag.step(.012f, true) && drag.hand.direct && drag.hand.onBar(drag.hand.u, drag.hand.v));
  x = .04f;
  CHECK(!drag.step(.012f, false) && drag.hand.moving);
  CHECK(!drag.step(.045f, false) && drag.hand.captured < 0);

  Gesture tap(.05f);
  aimValid = false;
  CHECK(!tap.step(.045f, false));
  z = .004f;
  CHECK(tap.step(.045f, false));
  CHECK(!tap.step(.012f, true) && tap.hand.captured < 0);
  CHECK(!tap.step(.045f, false));
}

int main() {
  controllerFailures();
  fullscreenPointer();
  palmHeight();
  raiseToAim();
  resetRemoteAim();
  remoteGrabTransitions();
  remoteGrabAcrossGap();
  lowDirectInput();
  recenterAfterTrackingLoss();
  focusLostOnRelease();
  pinchRelease(.05f);  // direct
  pinchRelease(.5f);  // ray
  switchHands();
  interruptedOpening();
  for (bool near : {false, true})
    for (bool filter : {false, true}) livePointerAndRelease(near, filter);
  panelPinchesStayPut(false, false);
  panelPinchesStayPut(false, true);
  panelPinchesStayPut(true, false);
  panelPinchesStayPut(true, true);
  shortHandleCrossing(true);
  shortHandleCrossing(false);
  dragAndTouch();
  return failed ? 1 : 0;
}
