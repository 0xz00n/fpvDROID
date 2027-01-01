// Fetch the device's bind pose once. Vertices stay in memory for this OpenXR
// session only. Skin in LOCAL space once per frame and share between eyes.
struct RuntimeHand {
  struct Vertex {
    XrVector3f position, normal;
    float accent;
  };
  std::vector<XrPosef> bind;
  std::vector<XrVector3f> positions, normals;
  std::vector<XrVector4sFB> indices;
  std::vector<XrVector4f> weights;
  std::vector<Vertex> vertices;
  GLuint vao{}, buffer{};
  GLsizei count{};
  using V = XrVector3f;
  struct Extent {
    V radius{};
    bool used{};
  };
  Extent extent[XR_HAND_JOINT_COUNT_EXT]{};
  float minSum{}, maxSum{};

  // Each positive influence is a point in a joint's bind-space box.
  // After posing, their blend is inside the union's AABB scaled by
  // the sum of weights. Do not assume the runtime normalized them.
  void cacheExtents() {
    for (auto &e : extent) e = {};
    minSum = maxSum = 1.f;
    for (size_t i = 0; i < positions.size(); ++i) {
      float sum = 0;
      auto include = [&](int id, float weight) {
        if (weight <= 0 || id < 0 || id >= XR_HAND_JOINT_COUNT_EXT) return;
        const V d = WindowPlacement::sub(positions[i], bind[id].position);
        auto &e = extent[id];
        e.used = true;
        e.radius = {std::max(e.radius.x, std::abs(d.x)), std::max(e.radius.y, std::abs(d.y)),
                    std::max(e.radius.z, std::abs(d.z))};
        sum += weight;
      };
      auto [a, b, c, d] = indices[i];
      auto [p, q, r, s] = weights[i];
      include(a, p);
      include(b, q);
      include(c, r);
      include(d, s);
      minSum = std::min(minSum, sum);
      maxSum = std::max(maxSum, sum);
    }
  }

  bool load(PFN_xrGetHandMeshFB fetch, XrHandTrackerEXT tracker) {
    XrHandTrackingMeshFB m{XR_TYPE_HAND_TRACKING_MESH_FB};
    if (!tracker || XR_FAILED(fetch(tracker, &m)) || !m.vertexCountOutput || !m.indexCountOutput ||
        m.jointCountOutput != XR_HAND_JOINT_COUNT_EXT)
      return false;
    m.jointCapacityInput = m.jointCountOutput;
    m.vertexCapacityInput = m.vertexCountOutput;
    m.indexCapacityInput = m.indexCountOutput;
    bind.resize(m.jointCountOutput);
    positions.resize(m.vertexCountOutput);
    normals.resize(m.vertexCountOutput);
    weights.resize(m.vertexCountOutput);
    indices.resize(m.vertexCountOutput);
    std::vector<int16_t> triangles(m.indexCountOutput);
    m.jointBindPoses = bind.data();
    m.vertexPositions = positions.data();
    m.vertexNormals = normals.data();
    m.vertexBlendIndices = indices.data();
    m.vertexBlendWeights = weights.data();
    m.indices = triangles.data();
    {
      // These outputs are required only for the fetch. Release them before
      // allocating the per-session skinned vertices.
      std::vector<XrVector2f> uv(m.vertexCountOutput);
      std::vector<XrHandJointEXT> parents(m.jointCountOutput);
      std::vector<float> radii(m.jointCountOutput);
      m.vertexUVs = uv.data();
      m.jointParents = parents.data();
      m.jointRadii = radii.data();
      if (XR_FAILED(fetch(tracker, &m))) return false;
    }
    vertices.resize(positions.size());
    cacheExtents();

    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    GLuint element{};
    glGenBuffers(1, &element);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, element);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, triangles.size() * sizeof(int16_t), triangles.data(), GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, normal));
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, accent));
    for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
    glBindVertexArray(0);
    count = m.indexCountOutput;
    return true;
  }

  static XrQuaternionf relative(XrQuaternionf a, XrQuaternionf b) {
    // a * inverse(b), both unit quaternions
    return {a.x * b.w - a.w * b.x - a.y * b.z + a.z * b.y, a.y * b.w - a.w * b.y - a.z * b.x + a.x * b.z,
            a.z * b.w - a.w * b.z - a.x * b.y + a.y * b.x, a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z};
  }

  // Cache three rotated axes per joint. Both eyes share the same skinned mesh,
  // and every vertex influenced by a joint reuses its rotation and translation.
  struct Joint {
    XrVector3f x, y, z, position;
    XrVector3f rotate(XrVector3f v) const {
      using W = WindowPlacement;
      return W::addScaled(W::addScaled(W::addScaled({}, x, v.x), y, v.y), z, v.z);
    }
  };

  enum class Result { Missing, Outside, Ready };
  Result skin(const HandInput &hands, int side, const XrView (*views)[2] = nullptr) {
    if (!count || !hands.tracked[side]) return Result::Missing;
    using W = WindowPlacement;
    auto *j = hands.joints[side];
    float scale = hands.scale[side];
    Joint transforms[XR_HAND_JOINT_COUNT_EXT];
    for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
      constexpr auto valid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
      if ((j[i].locationFlags & valid) != valid) return Result::Missing;
      auto &t = transforms[i];
      const auto rotation = relative(j[i].pose.orientation, bind[i].orientation);
      t.x = W::rotate(rotation, {1, 0, 0});
      t.y = W::rotate(rotation, {0, 1, 0});
      t.z = W::rotate(rotation, {0, 0, 1});
      t.position = W::addScaled(j[i].pose.position, t.rotate(bind[i].position), -scale);
    }
    if (views && minSum > 0 && outsideJoints(*views, j, transforms, scale)) return Result::Outside;
    V lo{}, hi{};
    for (size_t i = 0; i < vertices.size(); ++i) {
      auto [a, b, c, d] = indices[i];
      auto [p, q, r, s] = weights[i];
      Vertex v{};
      auto blend = [&](int id, float w) {
        if (w <= 0 || id < 0 || id >= XR_HAND_JOINT_COUNT_EXT) return;
        auto &t = transforms[id];
        auto point = W::addScaled(t.position, t.rotate(positions[i]), scale);
        v.position = W::addScaled(v.position, point, w);
        v.normal = W::addScaled(v.normal, t.rotate(normals[i]), w);
        if (id == XR_HAND_JOINT_INDEX_DISTAL_EXT || id == XR_HAND_JOINT_THUMB_DISTAL_EXT ||
            id == XR_HAND_JOINT_INDEX_TIP_EXT || id == XR_HAND_JOINT_THUMB_TIP_EXT)
          v.accent += w * hands.strength[side];
      };
      blend(a, p);
      blend(b, q);
      blend(c, r);
      blend(d, s);
      vertices[i] = v;
      // Fold the exact stereo bounds into skinning, in vertex order. Include
      // the wrist and triangles that cross a view with all corners outside.
      const V pnt = v.position;
      if (!i)
        lo = hi = pnt;
      else {
        lo = {std::min(lo.x, pnt.x), std::min(lo.y, pnt.y), std::min(lo.z, pnt.z)};
        hi = {std::max(hi.x, pnt.x), std::max(hi.y, pnt.y), std::max(hi.z, pnt.z)};
      }
    }
    return views && !vertices.empty() && outsideBox(*views, lo, hi) ? Result::Outside : Result::Ready;
  }

  bool outsideJoints(const XrView (&views)[2], const XrHandJointLocationEXT *j, const Joint *transforms,
                     float scale) const {
    V lo{}, hi{};
    bool first = true;
    for (int i = 0; i < XR_HAND_JOINT_COUNT_EXT; ++i) {
      if (!extent[i].used) continue;
      const V r = extent[i].radius;
      const auto &t = transforms[i];
      const auto p = j[i].pose.position;
      auto axis = [&](float x, float y, float z, float center, float &low, float &high) {
        const float d = std::abs(scale) * (std::abs(x) * r.x + std::abs(y) * r.y + std::abs(z) * r.z);
        low = first ? center - d : std::min(low, center - d);
        high = first ? center + d : std::max(high, center + d);
      };
      axis(t.x.x, t.y.x, t.z.x, p.x, lo.x, hi.x);
      axis(t.x.y, t.y.y, t.z.y, p.y, lo.y, hi.y);
      axis(t.x.z, t.y.z, t.z.z, p.z, lo.z, hi.z);
      first = false;
    }
    if (first) return false;
    // Round outwards as well as retaining the normal 1 cm guard.
    auto low = [&](float a) { return a * (a < 0 ? maxSum : minSum) - .001f; };
    auto high = [&](float a) { return a * (a < 0 ? minSum : maxSum) + .001f; };
    return outsideBox(views, {low(lo.x), low(lo.y), low(lo.z)}, {high(hi.x), high(hi.y), high(hi.z)});
  }

  static bool outsideBox(const XrView (&views)[2], V lo, V hi) {
    using W = WindowPlacement;
    for (const auto &view : views) {
      const auto &f = view.fov;
      // Same tangent planes as the hand vertex shader. Transform
      // each inward normal into LOCAL and test its furthest corner.
      auto outside = [&](V normal) {
        V n = W::rotate(view.pose.orientation, normal);
        V corner{n.x >= 0 ? hi.x : lo.x, n.y >= 0 ? hi.y : lo.y, n.z >= 0 ? hi.z : lo.z};
        V d = W::sub(corner, view.pose.position);
        return n.x * d.x + n.y * d.y + n.z * d.z < -.01f * W::length(n);
      };
      if (!outside({1, 0, std::tan(f.angleLeft)}) && !outside({-1, 0, -std::tan(f.angleRight)}) &&
          !outside({0, 1, std::tan(f.angleDown)}) && !outside({0, -1, -std::tan(f.angleUp)}))
        return false;
    }
    return true;
  }

  void upload() {
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * vertices.size(), vertices.data(), GL_STREAM_DRAW);
  }
};
