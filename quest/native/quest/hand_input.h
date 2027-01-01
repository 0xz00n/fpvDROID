// The selected hand in the window's coordinates (window_placement.h). A fingertip can press the panel directly.
// Only a pinch starting on the handle moves the window. Keep that grab direct or remote
// even if the window comes within reach while it is being moved.
struct HandInput : WindowPlacement {
  XrHandTrackerEXT tracker[2]{};
  PFN_xrLocateHandJointsEXT locate{};
  bool pinchArmed = false;
  XrHandJointLocationEXT joints[2][XR_HAND_JOINT_COUNT_EXT]{};
  bool tracked[2]{};
  int selected = 0;  // 0 right, 1 left, as in tracker
  bool meshEnabled = false;
  float scale[2]{1, 1};
  float strength[2]{};
  XrTime lastSample = 0;
  unsigned poseGeneration = 0;
  float u = 0, v = 0;  // fractions of the full panel from its top left, before the 4:3 crop
  bool rayActive = false;
  V rayOrigin{};
  bool activate = false;
  bool swept = false;
  float pressU = 0, pressV = 0;
  bool opening = false;
  bool requireClosure = false;
  int pressSize = 0;
  bool pressNarrow = false;
  V pressIndex{}, pressThumb{};
  static constexpr float closeGap = .021f, releaseGap = .036f;
  bool distancePinch = false;

  // LOCAL +Y points up. Report the palm's distance down from the eyes even with the filter off.
  static constexpr int noHeight = -10000;
  int thresholdCm = 0, delayMs = 150, marginCm = 5;
  int heightMm = noHeight;
  int lastThresholdCm = thresholdCm, lastDelayMs = delayMs, lastMarginCm = marginCm;
  struct Remote {
    XrTime readyAt = 0;
    bool ready = false;
  } remote;

  // Called only with measured fingers, a tracked palm and a ray hitting the panel or handle.
  bool remoteReady(XrTime time, bool open) {
    if (remote.ready && heightMm <= (thresholdCm + marginCm) * 10) return true;
    if (!open || heightMm > thresholdCm * 10) {
      remote = {};
      return false;
    }
    if (!remote.readyAt) remote.readyAt = time + delayMs * 1000000LL;
    remote.ready = time >= remote.readyAt;
    return remote.ready;
  }

  // Joint positions are centres, so the finger pad touches just before z=0.
  // A new page under a stationary finger must never receive another press.
  struct Touch {
    bool armed = false, down = false;
    XrTime last = 0;
    V previous{};
    XrPosef pose{};
    float width = 0;
    bool cropped = false;

    // The anchor is fixed between moves. Never join samples expressed in
    // different panel frames, even if the fingertip itself stayed still.
    bool samePanel(const XrPosef &panel, float span, bool narrow) const {
      const auto &a = pose.position, &b = panel.position;
      const auto &q = pose.orientation, &r = panel.orientation;
      return width == span && cropped == narrow && a.x == b.x && a.y == b.y && a.z == b.z && q.x == r.x && q.y == r.y &&
             q.z == r.z && q.w == r.w;
    }

    bool update(XrTime time, const XrPosef &panel, float span, bool narrow, V &finger, bool open) {
      if (time <= last || time - last > 100000000) *this = {};
      last = time;
      // Drop the approach on a geometry change, but keep an existing
      // contact down when opening controls expands a fitted picture.
      if (armed && !samePanel(panel, span, narrow)) armed = false;
      if (finger.z >= .032f) {
        pose = panel;
        width = span;
        cropped = narrow;
        down = false;
        armed = open;
      }
      if (!open) armed = false;
      if (!armed) return false;
      constexpr float contact = .006f;
      if (finger.z > contact) {
        previous = finger;
        return false;
      }
      // Arming requires a sample above contact. Use the last segment
      // of the approach so lateral motion after contact cannot retarget it.
      const float t = (previous.z - contact) / (previous.z - finger.z);
      finger = addScaled(previous, sub(finger, previous), t);
      armed = false;
      return true;
    }
  } touch;  // selectHand cancels an approach before changing trackers

  // A valid ray can cross the gap between the handle and video during a grab.
  // Forget the dwell and click, but keep following the pinch until release.
  void disarm() {
    rayActive = false;
    remote = {};
    if (captured >= 0) swept = true;
    pinchArmed = false;
    requireClosure = false;
    activate = false;
  }

  void cancelPinch() {
    disarm();
    opening = false;
    if (captured >= 0) release(false);
    distancePinch = false;
  }

  void cancel() {
    cancelPinch();
    heightMm = noHeight;
    // Recenter can leave the same hand tracked in a new LOCAL space.
    ++poseGeneration;
    lastSample = 0;
    touch = {};
  }

  // Only a failed tracker creation permits a fallback. Losing sight of
  // the preferred hand must never transfer control to the other hand.
  bool availableHand(bool preferLeft) const {
    return !tracker[preferLeft] && tracker[!preferLeft] ? !preferLeft : preferLeft;
  }

  void selectHand(bool left) {
    const int next = left ? 1 : 0;
    if (next == selected) return;
    cancel();
    tracked[selected] = false;
    strength[selected] = 0;
    selected = next;
  }

  void init(XrInstance instance, XrSession session) {
    locate = proc<PFN_xrLocateHandJointsEXT>(instance, "xrLocateHandJointsEXT");
    auto create = proc<PFN_xrCreateHandTrackerEXT>(instance, "xrCreateHandTrackerEXT");
    for (int i = 0; i < 2; ++i) {
      XrHandTrackerCreateInfoEXT info{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
      info.hand = i ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
      info.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
      if (XR_FAILED(create(session, &info, &tracker[i]))) tracker[i] = XR_NULL_HANDLE;
    }
  }

  // True when the panel has a pointer. HandRenderer uses the joints even when the pointer misses
  // or the session has lost input focus. Only activate asks QuestActivity to operate a control.
  bool sample(XrSpace local, XrTime time, XrPosef &panel, int size, bool focused, V head) {
    // A stale capture must not turn a tracking gap into a click or a
    // discontinuous drag. Still locate the selected hand this frame.
    if (lastSample && (time < lastSample || time - lastSample > 100000000)) cancel();
    lastSample = time;
    const int i = selected;
    activate = false;
    rayActive = false;
    XrHandTrackingAimStateFB aim{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
    XrHandTrackingScaleFB sizing{XR_TYPE_HAND_TRACKING_SCALE_FB};
    if (meshEnabled) aim.next = &sizing;
    XrHandJointLocationsEXT out{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
    out.next = &aim;
    out.jointCount = XR_HAND_JOINT_COUNT_EXT;
    out.jointLocations = joints[i];
    XrHandJointsLocateInfoEXT info{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
    info.baseSpace = local;
    info.time = time;
    bool active = tracker[i] && XR_SUCCEEDED(locate(tracker[i], &info, &out)) && out.isActive;
    tracked[i] = active;
    scale[i] = sizing.currentOutput > 0 ? sizing.currentOutput : 1;
    strength[i] = active ? aim.pinchStrengthIndex : 0;
    const auto &palm = joints[i][XR_HAND_JOINT_PALM_EXT];
    constexpr auto trackedPosition = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    heightMm = focused && active && (palm.locationFlags & trackedPosition) == trackedPosition
                   ? int(std::lround((head.y - palm.pose.position.y) * 1000.f))
                   : noHeight;
    if (thresholdCm != lastThresholdCm || delayMs != lastDelayMs || marginCm != lastMarginCm) {
      if ((thresholdCm || lastThresholdCm) && (captured < 0 || !direct)) cancelPinch();
      lastThresholdCm = thresholdCm;
      lastDelayMs = delayMs;
      lastMarginCm = marginCm;
    }
    auto &index = joints[i][XR_HAND_JOINT_INDEX_TIP_EXT];
    auto &thumb = joints[i][XR_HAND_JOINT_THUMB_TIP_EXT];
    const bool locked = captured >= 0;
    // Keep the renderer's sample even when gestures are unavailable. Neither a
    // tap nor a grab can survive this case, so skip all panel and tip math.
    if (!focused || !active || !(index.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) ||
        (aim.status & (XR_HAND_TRACKING_AIM_SYSTEM_GESTURE_BIT_FB | XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB))) {
      touch = {};
      cancelPinch();
      return false;
    }
    auto [x, y, z, w] = panel.orientation;
    XrQuaternionf inv{-x, -y, -z, w};
    const float span = width(size);
    const bool thumbValid = thumb.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT;
    const bool pinching = aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB;
    const bool measured = (index.locationFlags & thumb.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
    const float gap = thumbValid ? length(sub(index.pose.position, thumb.pose.position)) : 0;
    // After a gap or hand switch the pinch flag can lag the fingers.
    // Require an observed opening to arm either kind of grab. A tracked
    // index can still tap when the thumb is unavailable.
    const bool relaxed = !pinching && strength[i] < .55f;
    const bool opened = measured && thumbValid && relaxed && gap >= releaseGap;
    if (opened) requireClosure = false;
    const bool armed = opened || (measured && thumbValid && pinchArmed);
    // An oblique approach can start outside the cropped picture. Test
    // bounds at contact and consume even a miss until the finger lifts.
    const bool canTap = !locked && (index.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
    auto finger = canTap ? rotate(inv, sub(index.pose.position, panel.position)) : V{};
    if (canTap && finger.z >= -.06f && finger.z <= .12f) {
      const auto &knuckle = joints[i][XR_HAND_JOINT_INDEX_PROXIMAL_EXT];
      const bool open = relaxed && (!thumbValid || !measured || gap > .035f) &&
                        (!(knuckle.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) ||
                         rotate(inv, sub(knuckle.pose.position, index.pose.position)).z > .018f);
      const bool crossed = touch.update(time, panel, span, narrow, finger, open);
      const float fx = .5f + finger.x / span, fy = .5f - finger.y / (span * 9 / 16);
      const bool over = hit(fx, fy) && !onBar(fx, fy);
      touch.down = over && (touch.down || crossed);
      if (over && (touch.down || (open && finger.z <= .09f))) {
        // Use the tip even without a runtime aim ray. Never start a
        // second gesture by closing the thumb during a touch.
        remote = {};
        pinchArmed = !touch.down && armed;
        activate = crossed;
        u = fx;
        v = fy;
        return true;
      }
    } else
      touch = {};
    V tip = addScaled(index.pose.position, sub(thumb.pose.position, index.pose.position), .5f);
    V contact = rotate(inv, sub(tip, panel.position));
    float px = .5f + contact.x / span, py = .5f - contact.y / (span * 9 / 16);
    bool close = std::abs(contact.z) < .09f && hit(px, py);
    bool aimValid = aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB;
    const bool byTouch = locked ? direct : close;
    // Aim can recover before the runtime recognizes a pinch. Once a
    // direct grab uses measured tips, keep using them until release.
    const bool useDistance = byTouch && (!aimValid || (locked && distancePinch));
    const bool valid = thumbValid && (useDistance ? measured : aimValid);
    // Without the filter a valid ray can still hover with an inferred tip.
    // Never turn a change of pinch flag during tracking loss into a click.
    if (!valid || (locked && !measured)) {
      cancelPinch();
      return false;
    }
    V start = aim.aimPose.position;
    V direction = rotate(aim.aimPose.orientation, {0, 0, -1});
    const bool handle = locked && onBar(pressU, pressV);
    const bool checkRay = !byTouch && (!handle || thresholdCm);
    const bool missed =
        checkRay && !rayHit(rotate(inv, sub(start, panel.position)), rotate(inv, direction), span, px, py);
    bool visible = true;
    if (byTouch) {
      remote = {};
    } else if (thresholdCm) {
      if (!measured || heightMm == noHeight) {
        cancelPinch();
        return false;
      }
      if (missed) disarm();
      // A miss or a low hand hides the pointer until a fresh open dwell.
      visible = !missed && remoteReady(time, !locked && opened);
      if (!visible && !locked) {
        pinchArmed = false;
        return false;
      }
    }
    if (locked && !handle) visible = visible && !missed && (!direct || hit(px, py));
    // A control pinch can end without opening all the way to the initial arming gap.
    // Require two relaxed samples with measured separation to reject pinch flag flicker.
    // The handle and distance-only pinches still require the full physical release.
    const bool partial = locked && !handle && !useDistance && relaxed && gap >= .025f && gap < releaseGap;
    const bool released = partial && opening;
    opening = partial && !released;
    const bool stillClosed = locked && gap < releaseGap && !released;
    // After a short release a flickering runtime bit alone cannot start the next pinch.
    if (released) requireClosure = true;
    const bool held = stillClosed || ((useDistance ? gap < closeGap : pinching) &&
                                      (!requireClosure || gap < closeGap));
    const bool pressed = held && pinchArmed && measured;
    // Keep the open observation through gradual closing. Consume it
    // even if the pinch starts outside the window.
    pinchArmed = visible && !held && (armed || released);
    if (!locked && missed) {
      // A pinch can start off-panel before the tips reach the short-release rearm gap.
      if (pinching) pinchArmed = false;
      return false;
    }
    rayActive = visible && !byTouch;
    rayOrigin = tip;
    if (locked) {
      // Only the handle pins the cursor. A control keeps its press origin for cancellation
      // while the dot, laser and hover continue following the hand, even after a sweep.
      if (!handle) {
        u = px;
        v = py;
      }
      if (!handle && !swept) {
        swept = size != pressSize || narrow != pressNarrow || !visible || onBar(px, py) ||
                (!direct && !withinClick(px - pressU, py - pressV));
        // Motion may first appear on the release sample. Opening
        // the thumb alone can shift the midpoint a full drag distance.
        // Require both tips to have moved beyond small pinch jitter.
        if (direct && length(sub(tip, startTip)) >= dragDistance &&
            length(sub(index.pose.position, pressIndex)) >= dragDistance / 2 &&
            length(sub(thumb.pose.position, pressThumb)) >= dragDistance / 2)
          swept = true;
      }
      if (held) {
        distancePinch = useDistance;
        if (handle) drag(tip, start, direction, head, u, v, size, time, panel);
      } else {
        activate = release(visible && !swept && !handle);
      }
      return visible;
    }
    u = px;
    v = py;
    if (pressed) {
      requireClosure = false;
      swept = false;
      pressU = u;
      pressV = v;
      pressSize = size;
      pressNarrow = narrow;
      pressIndex = index.pose.position;
      pressThumb = thumb.pose.position;
      distancePinch = useDistance;
      V point = addScaled(panel.position, rotate(panel.orientation, {u - .5f, (.5f - v) * 9 / 16, 0}), span);
      begin(i, close, tip, start, point, head, time);
    }
    return true;
  }

  bool position(XrCompositionLayerQuad &cursor, const XrPosef &pose, float width) {
    // Watch may have changed the crop since sample(). Check the frame being submitted.
    if (!hit(u, v)) {
      if (thresholdCm && rayActive) disarm();
      return false;
    }
    cursor.pose = pose;
    auto offset = rotate(pose.orientation, {(u - .5f) * width, (.5f - v) * width * 9 / 16, 0});
    cursor.pose.position = addScaled(pose.position, offset, 1);
    cursor.size = {width * .024f, width * .024f};
    return true;
  }
};
