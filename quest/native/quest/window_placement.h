// Startup and LOCAL changes need a fresh anchor. Only a user request gets a confirmation.
struct Recenter {
  bool pending = true;
  bool confirmation = false;

  void request() { pending = confirmation = true; }

  // Keep the stick click across incomplete poses. Back, Scan and Record take precedence.
  // Return true on the frame that should place the window.
  bool update(XrSpaceLocationFlags flags, bool focused, int &keys) {
    if (keys & 16) {
      request();
      // A tilted click must not retune the channel, or a chord become an A-only confirmation.
      keys &= 2 | 4 | 8;
    }
    constexpr auto valid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if ((flags & valid) != valid) return false;
    const bool place = pending;
    pending = false;
    // QuestActivity handles one controller action per frame. Don't replace another key with the notice.
    if (confirmation && focused && !keys) {
      keys = 16;
      confirmation = false;
    }
    return place;
  }
};

// All positions are metres in LOCAL space. A grab keeps one point on the
// screen under the hand, even as the plane turns to face the viewer.
struct WindowPlacement {
  using V = XrVector3f;
  static V sub(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
  static V addScaled(V a, V b, float scale) { return {a.x + scale * b.x, a.y + scale * b.y, a.z + scale * b.z}; }
  static float length(V a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
  static V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
  static V rotate(XrQuaternionf q, V v) {
    V axis{q.x, q.y, q.z};
    auto t = cross(axis, v);
    return addScaled(addScaled(v, t, 2 * q.w), cross(axis, t), 2);
  }
  static XrQuaternionf facing(float yaw, float pitch) {
    float s = std::sin(yaw / 2), c = std::cos(yaw / 2), a = std::sin(pitch / 2), b = std::cos(pitch / 2);
    return {c * a, s * b, -s * a, c * b};
  }
  static constexpr float bar = 1.08f;
  // QuestPanel.drawHandles paints four horizontal tiles. Both crops are
  // vertically centred, so the Android image flip keeps their bounds.
  static constexpr int handleTile = 512, handleHeight = 224;
  static void positionHandle(XrCompositionLayerQuad &quad, XrPosef anchor, float width, bool hint, bool moving,
                             bool hover) {
    quad.pose = anchor;
    float y = bar;
    if (hint) {
      const int tile = moving ? 3 : hover ? 2 : 1;
      // Inset into transparent texels to isolate neighbouring tiles under filtering.
      constexpr int inset = 8, span = handleTile - 2 * inset;
      quad.subImage.imageRect = {{tile * handleTile + inset, 0}, {span, handleHeight}};
      quad.size = {width * span / 1600, width * handleHeight / 1600};
      y = 1.f;  // tile centre is at panel y = 900, the bar in it at 972
    } else {
      quad.subImage.imageRect = {{0, (handleHeight - 64) / 2}, {handleTile, 64}};
      const float scale = moving ? .25f : hover ? .23f : .18f;
      quad.size = {width * scale, width * scale / 8};
    }
    auto offset = rotate(anchor.orientation, {0, (.5f - y) * 9 / 16, 0});
    quad.pose.position = addScaled(anchor.position, offset, width);
  }
  static bool onBar(float x, float y) { return x >= .36f && x <= .64f && std::abs(y - bar) <= .068f; }
  // Keep hit testing, drag math and cursor positions in the full canvas coordinates.
  // A fitted 4:3 image occupies the middle 75% of this 16:9 canvas.
  bool narrow = false;
  XrRect2Di visibleRect(int width, int height) const {
    int inset = narrow ? width / 8 : 0;
    return {{inset, 0}, {width - 2 * inset, height}};
  }
  bool hit(float x, float y) const {
    float inset = narrow ? .125f : 0.f;
    return (x >= inset && x < 1 - inset && y >= 0 && y < 1) || onBar(x, y);
  }
  // The ray is in panel space. Use the same projection for hover and
  // click cancellation, even when the panel is angled or cropped.
  bool rayHit(V origin, V dir, float span, float &u, float &v) const {
    if (dir.z >= -.01f || origin.z <= 0) return false;
    const auto point = addScaled(origin, dir, -origin.z / dir.z);
    u = .5f + point.x / span;
    v = .5f - point.y / (span * 9 / 16);
    return hit(u, v);
  }
  static bool withinClick(float du, float dv) {
    // Half the 80-pixel menu row pitch on the 1600 x 900 canvas.
    const float x = du * 1600, y = dv * 900;
    return x * x + y * y <= 40 * 40;
  }
  float depth = 2.f;
  // Compress the physical width at arm's length so the controls remain reachable.
  static float widthAtTwoMetres(int size) { return 2.2f + .55f * size; }
  float width(int size) const { return widthAtTwoMetres(size) * std::pow(depth * .5f, .8f); }
  static constexpr float dragDistance = .028f;
  int captured = -1;
  bool direct = false, moving = false;
  V startTip{}, startPoint{}, smoothed{};
  float startRange{}, startReach{}, rayLength{}, startDepth{};
  XrTime since{}, last{};

  void begin(int hand, bool near, V tip, V origin, V point, V head, XrTime now) {
    captured = hand;
    direct = near;
    moving = false;
    startTip = tip;
    startPoint = smoothed = point;
    startRange = length(sub(point, head));
    startReach = length(sub(tip, head));
    rayLength = length(sub(point, origin));
    startDepth = depth;
    since = last = now;
  }

  // A direct grab follows the finger midpoint one-to-one. For a ray grab,
  // arm extension changes reach independently from the pointing direction.
  void drag(V tip, V origin, V direction, V head, float u, float v, int size, XrTime now, XrPosef &pose) {
    float dt = std::clamp(float(now - last) * 1e-9f, 0.f, .05f);
    last = now;
    V target = addScaled(startPoint, sub(tip, startTip), 1);
    if (!direct) {
      V aim = sub(addScaled(origin, direction, rayLength), head);
      float reach = length(sub(tip, head)) - startReach;
      float range = startRange * std::exp(std::clamp(5.6f * reach, -2.f, 2.f));
      target = addScaled(head, aim, range / std::max(.01f, length(aim)));
    }
    if (!moving) {
      float travel = length(sub(tip, startTip));
      float sweep = length(sub(target, startPoint)) / std::max(.1f, startRange);
      if (travel < dragDistance && (direct || now - since < 160000000 || sweep < .07f)) return;
      moving = true;
    }
    // Keep the same jitter filter for small corrections. Bound its
    // trailing distance during a pull so the window stays under the grab
    // at release, without chasing the fingers as they open.
    const V delta = sub(target, smoothed);
    const float maxLag = direct ? .008f : std::max(.008f, .006f * length(sub(target, head)));
    const float residual = std::min(std::exp(-dt * 29.f), maxLag / std::max(.001f, length(delta)));
    smoothed = addScaled(target, delta, -residual);
    auto g = sub(smoothed, head);
    float r = length(g);
    if (r < .05f) return;
    // Solve for the panel centre, allowing for a grab away from the centre.
    // Grip distance squared = depth squared + in-plane offset squared.
    const float factor = widthAtTwoMetres(size) / 2;
    float x = (u - .5f) * factor, y = (.5f - v) * factor * 9 / 16;
    float offsets = x * x + y * y;
    float d = std::clamp(startDepth * r / std::max(.05f, startRange), .38f, 5.f);
    for (int k = 0; k < 4; ++k) {
      float offsetSq = offsets * 4 * std::pow(d * .5f, 1.6f);
      d = std::clamp(d - (d * d + offsetSq - r * r) / (2 * d + 1.6f * offsetSq / d), .38f, 5.f);
    }
    depth = d;
    const float span = width(size);
    x = (u - .5f) * span;
    y = (.5f - v) * span * 9 / 16;
    float pitch = std::asin(std::clamp(g.y / std::sqrt(y * y + d * d), -1.f, 1.f)) - std::atan2(y, d);
    pitch = std::clamp(pitch, -1.32f, 1.32f);
    float yaw = std::atan2(-g.x, -g.z) + std::atan2(x, d * std::cos(pitch) - y * std::sin(pitch));
    pose.orientation = facing(yaw, pitch);
    pose.position = addScaled(head, rotate(pose.orientation, {0, 0, -1}), d);
  }
  bool release(bool valid) {
    bool tap = captured >= 0 && valid && !moving;
    moving = false;
    captured = -1;
    return tap;
  }
};
