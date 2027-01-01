// fpvDROID on Quest. One OpenXR session presents the receiver picture to both eyes. Screen (render/screen.h)
// draws to the video surface on its own thread. QuestActivity draws the controls on another surface, so moving
// the window or pointing at a control costs no copy of the picture.
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <jni.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>
#include "refresh_gate.h"
#include "quest_trace.h"
#include "video_performance.h"
#include "controller_actions.h"

extern kp::RefreshGate questRefresh;

namespace {
void check(XrResult r, const char *op) {
  if (XR_FAILED(r)) throw std::runtime_error(std::string(op) + " failed (" + std::to_string(r) + ")");
}
#define XR(call) check(call, #call)

template<class T> T proc(XrInstance instance, const char *name) {
  PFN_xrVoidFunction fn{};
  XR(xrGetInstanceProcAddr(instance, name, &fn));
  if (!fn) throw std::runtime_error(name);
  return reinterpret_cast<T>(fn);
}

// The Android producer draws into surface. The compositor reads the same swapchain through quad.
struct Panel {
  XrSwapchain chain{};
  jobject surface{};
  XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  XrCompositionLayerImageLayoutFB layout{XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB, nullptr,
                                         XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB};
};

#include "window_placement.h"
#include "hand_input.h"
#include "runtime_hand.h"
#include "hand_renderer.h"
#include "passthrough.h"

// One Viewer for the life of the session, on the thread that entered from QuestActivity. Only this thread
// uses env. It attaches the surface and sends refresh pulses. The render thread reports picture freshness
// through RefreshGate.
class Viewer {
  JNIEnv *env;
  jobject app;
  jclass activity;
  jmethodID attach, tick;
  jfieldID quit;
  EGLDisplay display{};
  EGLContext context{};
  EGLSurface pbuffer{};
  XrInstance instance{};
  XrSession session{};
  XrSpace local{}, view{};
  XrActionSet actions{};
  XrAction buttons[5]{}, stick{};
  Panel video, hud, pointer, handle, activationPlane;
  bool planeFailed = false;
  HandInput hands;
  bool haveHandPreference = false;
  HandRenderer handRenderer;
  Passthrough room;
  VideoPerformance performance;
  jmethodID roomStatus;
  int lastRoomStatus = -1;
  bool overlaysDrawn = false;
  bool running = false, visible = false, focused = false;
  Recenter recenter;
  XrTime recenterAt = 0;
  PFN_xrRequestDisplayRefreshRateFB requestRate{};
  PFN_xrGetDisplayRefreshRateFB getRate{};
  float lastRate = 0;
  using Clock = std::chrono::steady_clock;
  std::vector<float> choices;
  int wanted = -1;  // -1 before the first request, 0 for the system rate, otherwise the index in choices plus one
  Clock::time_point rateRetry{};

  jmethodID method(const char *name, const char *signature) const {
    auto id = env->GetMethodID(activity, name, signature);
    if (!id) throw std::runtime_error(std::string("Missing QuestActivity method ") + name);
    return id;
  }

  // A request can be refused or deferred. Only a rate reported by the runtime sets the clock for the screen.
  void activeRate(float hz) {
    if (hz > 0) lastRate = hz;
  }

  void rates() {
    auto enumerate = proc<PFN_xrEnumerateDisplayRefreshRatesFB>(instance, "xrEnumerateDisplayRefreshRatesFB");
    requestRate = proc<PFN_xrRequestDisplayRefreshRateFB>(instance, "xrRequestDisplayRefreshRateFB");
    getRate = proc<PFN_xrGetDisplayRefreshRateFB>(instance, "xrGetDisplayRefreshRateFB");
    uint32_t n = 0;
    XR(enumerate(session, 0, &n, nullptr));
    choices.resize(n);
    XR(enumerate(session, n, &n, choices.data()));
    float initialRate = 0;
    XR(getRate(session, &initialRate));
    activeRate(initialRate);
    auto notify = method("displayRates", "([F)V");
    auto list = env->NewFloatArray(n);
    if (!list) throw std::runtime_error("Could not allocate display rates");
    if (n) env->SetFloatArrayRegion(list, 0, n, choices.data());
    if (env->ExceptionCheck()) throw std::runtime_error("Could not copy display rates");
    env->CallVoidMethod(app, notify, list);
    env->DeleteLocalRef(list);
    if (env->ExceptionCheck()) throw std::runtime_error("Could not publish display rates");
  }
  int size = 1;
  ControllerInput controller;
  XrPosef anchor{{0, 0, 0, 1}, {0, 0, -2}};

  void graphics(XrGraphicsBindingOpenGLESAndroidKHR &binding) {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint attrs[] = {EGL_RENDERABLE_TYPE,
                      EGL_OPENGL_ES3_BIT,
                      EGL_SURFACE_TYPE,
                      EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                      EGL_RED_SIZE,
                      8,
                      EGL_GREEN_SIZE,
                      8,
                      EGL_BLUE_SIZE,
                      8,
                      EGL_ALPHA_SIZE,
                      8,
                      EGL_NONE};
    EGLint n = 0;
    if (!eglInitialize(display, nullptr, nullptr) || !eglChooseConfig(display, attrs, &binding.config, 1, &n) || !n)
      throw std::runtime_error("No GLES 3 display");
    EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLint dim[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    context = eglCreateContext(display, binding.config, EGL_NO_CONTEXT, ctx);
    pbuffer = eglCreatePbufferSurface(display, binding.config, dim);
    if (!context || !pbuffer || !eglMakeCurrent(display, pbuffer, pbuffer, context))
      throw std::runtime_error("Could not bind GLES");
    binding.display = display;
    binding.context = context;
  }

  void panel(Panel &p, int w, int h) {
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.width = w;
    info.height = h;
    auto create = proc<PFN_xrCreateSwapchainAndroidSurfaceKHR>(instance, "xrCreateSwapchainAndroidSurfaceKHR");
    XR(create(session, &info, &p.chain, &p.surface));
    // Android producers use top-left coordinates. Keep pose and aim rays in OpenXR space.
    p.quad.next = &p.layout;
    p.quad.space = local;
    p.quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    p.quad.subImage = {p.chain, {{0, 0}, {w, h}}, 0};
  }

  void paint(const char *name, jobject surface) {
    auto draw = method(name, "(Landroid/view/Surface;)V");
    env->CallVoidMethod(app, draw, surface);
    if (env->ExceptionCheck()) throw std::runtime_error(name);
  }

  // Allocate only on first preview. The three colours share one static surface.
  bool heightGuide(XrVector3f head, int cm) {
    if (planeFailed) return false;
    auto &quad = activationPlane.quad;
    constexpr int tile = 512;
    if (!activationPlane.chain) {
      try {
        panel(activationPlane, 3 * tile, tile);
        paint("drawActivationPlane", activationPlane.surface);
      } catch (const std::runtime_error &) {
        // The optional guide must not take down video or the numeric calibration.
        if (env->ExceptionCheck()) env->ExceptionClear();
        planeFailed = true;
        auto notify = env->GetMethodID(activity, "drawActivationPlane", "(Landroid/view/Surface;)V");
        if (notify) env->CallVoidMethod(app, notify, nullptr);
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
      }
      quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      quad.subImage.imageRect.extent.width = tile;
      quad.size = {2.f, 2.f};
      quad.pose.orientation = {-.70710678f, 0, 0, .70710678f};  // normal up in LOCAL, regardless of head tilt
    }
    quad.pose.position = {head.x, head.y - cm * .01f, head.z};
    int colour = hands.heightMm == HandInput::noHeight ? 0 : hands.heightMm <= cm * 10 ? 1 : 2;
    quad.subImage.imageRect.offset.x = colour * tile;
    return true;
  }

  XrPath path(const char *s) {
    XrPath p{};
    XR(xrStringToPath(instance, s, &p));
    return p;
  }

  void bind() {
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    snprintf(set.actionSetName, sizeof(set.actionSetName), "receiver");
    snprintf(set.localizedActionSetName, sizeof(set.localizedActionSetName), "Receiver");
    XR(xrCreateActionSet(instance, &set, &actions));
    XrActionSuggestedBinding bindings[7]{};
    auto add = [&](int i, XrAction &a, const char *name, const char *input) {
      XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
      ci.actionType = i < 5 ? XR_ACTION_TYPE_BOOLEAN_INPUT : XR_ACTION_TYPE_VECTOR2F_INPUT;
      snprintf(ci.actionName, sizeof(ci.actionName), "%s", name);
      snprintf(ci.localizedActionName, sizeof(ci.localizedActionName), "%s", name);
      XR(xrCreateAction(actions, &ci, &a));
      bindings[i] = {a, path(input)};
    };
    add(0, buttons[0], "select", "/user/hand/right/input/a/click");
    add(1, buttons[1], "controls", "/user/hand/right/input/b/click");
    add(2, buttons[2], "scan", "/user/hand/left/input/x/click");
    add(3, buttons[3], "record", "/user/hand/left/input/y/click");
    add(4, buttons[4], "center", "/user/hand/right/input/thumbstick/click");
    add(5, stick, "navigate", "/user/hand/right/input/thumbstick");
    bindings[6] = {stick, path("/user/hand/left/input/thumbstick")};
    XrInteractionProfileSuggestedBinding suggest{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggest.interactionProfile = path("/interaction_profiles/oculus/touch_controller");
    suggest.suggestedBindings = bindings;
    suggest.countSuggestedBindings = 7;
    XR(xrSuggestInteractionProfileBindings(instance, &suggest));
    XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    ai.countActionSets = 1;
    ai.actionSets = &actions;
    XR(xrAttachSessionActionSets(session, &ai));
  }

  // A visible session can lose input focus without losing its picture.
  void show(bool on) {
    if (on == visible) return;
    if (!on) room.stop();
    visible = on;
    env->CallVoidMethod(app, attach, on ? video.surface : nullptr);
  }

  // Drain the pending events. False ends the session, including when the runtime asks for a new instance.
  bool events() {
    for (;;) {
      XrEventDataBuffer e{XR_TYPE_EVENT_DATA_BUFFER};
      XrResult r = xrPollEvent(instance, &e);
      if (r == XR_EVENT_UNAVAILABLE) return true;
      XR(r);
      if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) return false;
      // Use an announced change for the very next video pulse. Keep
      // xrGetDisplayRefreshRateFB off the path to releasing that pulse.
      if (e.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB)
        activeRate(reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB *>(&e)->toDisplayRefreshRate);
      if (e.type == XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT) {
        auto *event = reinterpret_cast<XrEventDataPerfSettingsEXT *>(&e);
        if (event->subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_THERMAL_EXT)
          performance.thermal(event->domain, event->toLevel);
      }
      if (e.type == XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB)
        room.stateChanged(reinterpret_cast<XrEventDataPassthroughStateChangedFB *>(&e)->flags);
      if (e.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        const auto &change = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending *>(&e);
        if (change.session == session && change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL)
          recenterAt = change.changeTime;
      }
      if (e.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
      auto state = reinterpret_cast<XrEventDataSessionStateChanged *>(&e)->state;
      focused = state == XR_SESSION_STATE_FOCUSED;
      if (!focused) {
        controller.cancel();
        hands.cancel();
      }
      show(focused || state == XR_SESSION_STATE_VISIBLE);
      if (env->ExceptionCheck()) throw std::runtime_error("Video surface change failed");
      if (state == XR_SESSION_STATE_READY) {
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
        begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        XR(xrBeginSession(session, &begin));
        // Paint the two static Android surfaces once, before the first
        // xrWaitFrame. Their contents survive STOPPING with the swapchains.
        if (!overlaysDrawn) {
          paint("drawPointer", pointer.surface);
          paint("drawHandle", handle.surface);
          overlaysDrawn = true;
        }
        running = true;
        wanted = -1;
        rateRetry = {};
      } else if (state == XR_SESSION_STATE_STOPPING) {
        performance.update(session, false);
        XR(xrEndSession(session));
        running = false;
        recenter = {};
        recenterAt = 0;
      } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING)
        return false;
    }
  }

  void center(const XrSpaceLocation &loc) {
    // Place the screen two metres along gaze, removing roll so the horizon stays level.
    auto [x, y, z, w] = loc.pose.orientation;
    float yaw = std::atan2(2 * (x * z + w * y), 1 - 2 * (x * x + y * y));
    float pitch = std::asin(std::clamp(2 * (w * x - y * z), -1.f, 1.f));
    hands.cancel();
    hands.depth = 2.f;
    anchor.orientation = WindowPlacement::facing(yaw, pitch);
    auto p = loc.pose.position;
    anchor.position = {p.x - 2 * std::sin(yaw) * std::cos(pitch), p.y + 2 * std::sin(pitch),
                       p.z - 2 * std::cos(yaw) * std::cos(pitch)};
  }

  void frame() {
    XrFrameState state{XR_TYPE_FRAME_STATE};
    XR(xrWaitFrame(session, nullptr, &state));
    const bool render = state.shouldRender && visible;
    const auto pulse = Clock::now();
    // As soon as xrWaitFrame returns, let Screen submit the latest strips while this thread prepares the layers.
    if (render) questRefresh.pulse(lastRate);
    XR(xrBeginFrame(session, nullptr));
    bool submittingRoom = false;
    int options = 0;
#ifdef FPVDROID_QUEST_TRACE
    double panelMs = 0, handMs = 0;
    unsigned overlays = 0;
    auto ms = [](auto elapsed) { return std::chrono::duration<double, std::milli>(elapsed).count(); };
#endif
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime = state.predictedDisplayTime;
    end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    const XrCompositionLayerBaseHeader *layers[7]{};
    if (render) {
      bool inputFocused = focused;
      int keys = pollController(controller, inputFocused, session, actions, buttons, stick);
      XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
      XR(xrLocateSpace(view, local, end.displayTime, &head));
      // The event can be delivered while the runtime is still using
      // the previous coordinate system. Apply it to the first new pose.
      if (recenterAt && end.displayTime >= recenterAt) {
        recenterAt = 0;
        recenter.pending = true;
        hands.cancel();
      }
      if (recenter.update(head.locationFlags, inputFocused, keys)) center(head);
      const bool positionValid = head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT;
      float hz = 0;
      // A transient failure must not turn off pacing and GPU priority.
      if (XR_SUCCEEDED(getRate(session, &hz))) activeRate(hz);
      // The first panel snapshot supplies the saved hand, even on a cold start.
      bool pointing = haveHandPreference &&
                      hands.sample(local, end.displayTime, anchor, size, inputFocused && positionValid, head.pose.position);
#ifdef FPVDROID_QUEST_TRACE
      const auto beforePanel = Clock::now();
#endif
      // QuestActivity.frame uses a 1600 by 900 canvas. Handle hits extend below it. With no hit, x is -1.
      // The low word carries PanelState.options plus two flags. Bits 0–1 give the size, 2–6 the menu,
      // recentre, room, overlay and 4:3 crop, 7–22 the rate index, 23 the hand, 24 the recording trace
      // marker and 25 the hint on the handle.
      const bool unfilteredRay = hands.rayActive && !hands.thresholdCm;
      const auto flags = env->CallLongMethod(app, tick, hud.surface, keys, lastRate, pointing ? int(hands.u * 1600) : -1,
                                             int(hands.v * 900), int(hands.activate), int(hands.captured >= 0),
                                             int(questRefresh.stalled()), hands.heightMm, int(unfilteredRay));
#ifdef FPVDROID_QUEST_TRACE
      panelMs = ms(Clock::now() - beforePanel);
#endif
      if (env->ExceptionCheck()) throw std::runtime_error("Panel draw failed");
      options = int(flags & 0xffffffffu);
      // HandActivation.flags in the upper word. A disabled gate still has a preview height.
      const int hand = int(flags >> 32);
      const int cm = hand & 127;
      hands.thresholdCm = (hand & (1 << 20)) ? cm : 0;
      if (unfilteredRay && hands.thresholdCm) pointing = false;  // match PanelState.pointerX on entry
      hands.delayMs = (hand >> 7) & 511;
      hands.marginCm = (hand >> 16) & 15;
      haveHandPreference = true;
      const bool left = hands.availableHand(options & (1 << 23));
      if (left != bool(hands.selected)) {
        hands.selectHand(left);
        pointing = false;
      }
      if (options & 8) recenter.request();
      size = options & 3;
      int index = (options >> 7) & 0xffff;
      const bool retryRate = rateRetry != Clock::time_point{} && pulse >= rateRetry;
      if (inputFocused && (wanted != index || retryRate) && index <= int(choices.size())) {
        // XR_FB_display_refresh_rate uses zero to release a preference.
        // The rate observed at startup may be a temporary idle rate.
        const float rate = index ? choices[index - 1] : 0.f;
        XrResult result = requestRate(session, rate);
        // A focus transition can race the request. Retry once, never
        // continuously on the XR thread if a rate was refused.
        rateRetry = XR_FAILED(result) && wanted != index ? pulse + std::chrono::seconds(1) : Clock::time_point{};
        wanted = index;
      }
      float width = hands.width(size);
      hands.narrow = (options & 64) != 0;
      pointing = pointing && hands.position(pointer.quad, anchor, width);
      video.quad.subImage.imageRect = hands.visibleRect(1920, 1080);
      hud.quad.subImage.imageRect = hands.visibleRect(1600, 900);
      video.quad.pose = hud.quad.pose = anchor;
      video.quad.size = hud.quad.size = {width * (hands.narrow ? .75f : 1.f), width * 9 / 16};
      end.layers = layers;
      // Keep the video opaque. Only the area outside the quads shows the room.
      const bool requested = (options & 16) != 0;
      submittingRoom = room.update(session, requested);
      const int status = room.status(requested);
      if (status != lastRoomStatus) {
        env->CallVoidMethod(app, roomStatus, status);
        if (env->ExceptionCheck()) throw std::runtime_error("Passthrough status update failed");
        lastRoomStatus = status;
      }
      if (submittingRoom) layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&room.layer);
      layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&video.quad);
      if ((hand & (1 << 21)) && inputFocused && positionValid && heightGuide(head.pose.position, cm)) {
        layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&activationPlane.quad);
      }
      if (options & 32) layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&hud.quad);
      layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&handle.quad);
      WindowPlacement::positionHandle(handle.quad, anchor, width, options & (1 << 25), hands.moving,
                                      pointing && hands.onBar(hands.u, hands.v));
      // The picture is itself a control, even when the menu and HUD are hidden.
      if (pointing)
        layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&pointer.quad);
#ifdef FPVDROID_QUEST_TRACE
      const auto beforeHands = Clock::now();
#endif
      const auto *target = pointing && hands.rayActive ? &pointer.quad.pose.position : nullptr;
      const bool showHand = handRenderer.render(session, end.displayTime, hands, target);
      if (showHand) {
        layers[end.layerCount++] = reinterpret_cast<XrCompositionLayerBaseHeader *>(&handRenderer.layer);
      }
#ifdef FPVDROID_QUEST_TRACE
      handMs = ms(Clock::now() - beforeHands);
      // Submitted HUD, handle hint, pointer and hand. No inference from layer count.
      overlays = ((options & 32) ? 1u : 0u) | ((options & (1 << 25)) ? 2u : 0u) | (pointing ? 4u : 0u) |
                 (showHand ? 8u : 0u);
#endif
    }
#ifdef FPVDROID_QUEST_TRACE
    const auto beforeEnd = Clock::now();
#endif
    XR(xrEndFrame(session, &end));
    const auto afterEnd = Clock::now();
    const double seconds = std::chrono::duration<double>(afterEnd.time_since_epoch()).count();
    const bool videoActive = render && focused && lastRate == 120 && !(options & 4) && questRefresh.recentVideo(seconds);
    performance.update(session, videoActive);
#ifdef FPVDROID_QUEST_TRACE
    if (render) {
      using namespace kp::trace;
      if (ns(pulse) - lastVideo.load(std::memory_order_relaxed) < 2000000000LL)
        xr.push(ns(pulse), ns(beforeEnd), ns(afterEnd), submittingRoom, bool(options & 4), bool(options & (1 << 24)),
                end.layerCount, duration(handMs), duration(panelMs), lastRate * 1000, handRenderer.timedOut,
                handRenderer.outside, overlays);
    }
#endif
  }

public:
  Viewer(JNIEnv *e, jobject a) : env(e), app(a), activity(e->GetObjectClass(a)) {
    if (!activity) throw std::runtime_error("Missing QuestActivity class");
    attach = method("attachVideo", "(Landroid/view/Surface;)V");
    roomStatus = method("passthroughStatus", "(I)V");
    tick = method("frame", "(Landroid/view/Surface;IFIIZZZIZ)J");
    quit = env->GetFieldID(activity, "quit", "Z");
    if (!quit) throw std::runtime_error("Missing QuestActivity quit flag");
  }

  void run() {
    JavaVM *vm{};
    if (env->GetJavaVM(&vm) != JNI_OK) throw std::runtime_error("Could not get Java VM");
    XrLoaderInitInfoAndroidKHR init{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    init.applicationVM = vm;
    init.applicationContext = app;
    auto loader = proc<PFN_xrInitializeLoaderKHR>(XR_NULL_HANDLE, "xrInitializeLoaderKHR");
    XR(loader(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR *>(&init)));
    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = vm;
    android.applicationActivity = app;
    std::vector<const char *> ext = {"XR_KHR_android_create_instance",
                                     "XR_KHR_opengl_es_enable",
                                     "XR_KHR_android_surface_swapchain",
                                     "XR_FB_display_refresh_rate",
                                     "XR_EXT_hand_tracking",
                                     "XR_FB_hand_tracking_aim",
                                     XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME};
    uint32_t count = 0;
    XR(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr));
    std::vector<XrExtensionProperties> available(count, {XR_TYPE_EXTENSION_PROPERTIES});
    XR(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, available.data()));
    auto optional = [&](const char *name) {
      for (auto &entry : available)
        if (std::string(entry.extensionName) == name) {
          ext.push_back(name);
          return true;
        }
      return false;
    };
    hands.meshEnabled = optional(XR_FB_HAND_TRACKING_MESH_EXTENSION_NAME);
    bool canQueryRoom = optional(XR_FB_PASSTHROUGH_EXTENSION_NAME);
    const bool canHint = optional(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &android;
    // Horizon uses the declared patch version to enumerate additional
    // display modes. Keep the 1.0 contract with the SDK's patch level.
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    snprintf(ci.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "fpvDROID XR");
    ci.enabledExtensionCount = ext.size();
    ci.enabledExtensionNames = ext.data();
    // Teardown owns only successfully created handles. A failed call can leave its output undefined.
    XrInstance newInstance{};
    XR(xrCreateInstance(&ci, &newInstance));
    instance = newInstance;
    PFN_xrVoidFunction hint{};
    if (canHint && XR_SUCCEEDED(xrGetInstanceProcAddr(instance, "xrPerfSettingsSetPerformanceLevelEXT", &hint)))
      performance.set = reinterpret_cast<PFN_xrPerfSettingsSetPerformanceLevelEXT>(hint);
    XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
    get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
    XR(xrGetSystem(instance, &get, &info.systemId));
    if (canQueryRoom) room.init(instance, info.systemId);
    XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    auto requirements =
        proc<PFN_xrGetOpenGLESGraphicsRequirementsKHR>(instance, "xrGetOpenGLESGraphicsRequirementsKHR");
    XR(requirements(instance, info.systemId, &req));
    XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    graphics(binding);
    info.next = &binding;
    XrSession newSession{};
    XR(xrCreateSession(instance, &info, &newSession));
    session = newSession;
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.poseInReferenceSpace.orientation.w = 1;
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XR(xrCreateReferenceSpace(session, &space, &local));
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR(xrCreateReferenceSpace(session, &space, &view));
    rates();
    bind();
    hands.init(instance, session);
    auto handStatus = method("handTrackers", "(ZZ)V");
    env->CallVoidMethod(app, handStatus, hands.tracker[0] != XR_NULL_HANDLE, hands.tracker[1] != XR_NULL_HANDLE);
    if (env->ExceptionCheck()) throw std::runtime_error("Hand tracker status update failed");
    handRenderer.init(instance, session, local, hands);
    panel(handle, 4 * WindowPlacement::handleTile, WindowPlacement::handleHeight);
    handle.quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    panel(pointer, 64, 64);
    pointer.quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    panel(video, 1920, 1080);
    panel(hud, 1600, 900);
    hud.quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    while (!env->GetBooleanField(app, quit) && events()) {
      if (running)
        frame();
      else
        usleep(10000);
    }
  }

  ~Viewer() {
    // A failed callback must not prevent detaching the video surface.
    if (env->ExceptionCheck()) env->ExceptionClear();
    show(false);
    if (session) xrDestroySession(session);
    if (instance) xrDestroyInstance(instance);
    if (display) {
      eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (pbuffer) eglDestroySurface(display, pbuffer);
      if (context) eglDestroyContext(display, context);
      eglTerminate(display);
    }
  }
};
}  // namespace

extern "C" JNIEXPORT void JNICALL Java_com_fpvdroid_app_QuestActivity_setVideoBrightness(JNIEnv *, jobject,
                                                                                         jfloat level) {
  questRefresh.brightness = std::clamp(level, .05f, 1.f);
}

#ifdef FPVDROID_QUEST_TRACE
extern "C" JNIEXPORT jint JNICALL Java_com_fpvdroid_app_QuestActivity_takeTrace(JNIEnv *env, jobject,
                                                                                jbyteArray buffer) {
  // Only the single diagnostic worker calls this. Keep the CSV as bytes
  // across JNI and reuse both buffers without blocking any producer.
  static std::string rows;
  if (rows.empty()) {
    kp::trace::drain(rows);
    if (rows.empty()) return 0;
  }
  const auto size = static_cast<jsize>(rows.size());
  if (size > env->GetArrayLength(buffer)) return -size;
  env->SetByteArrayRegion(buffer, 0, size, reinterpret_cast<const jbyte *>(rows.data()));
  rows.clear();
  return size;
}
#endif

extern "C" JNIEXPORT jstring JNICALL Java_com_fpvdroid_app_QuestActivity_runViewer(JNIEnv *env, jobject app) {
  try {
    Viewer(env, app).run();
    if (env->ExceptionCheck()) throw std::runtime_error("Video surface detach failed");
  } catch (const std::exception &error) {
    // Construction and the final detach can also leave a pending Java exception.
    if (env->ExceptionCheck()) env->ExceptionClear();
    return env->NewStringUTF(error.what());
  }
  return nullptr;
}
