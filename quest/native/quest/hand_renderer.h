// The tracked hand and its pointer, drawn once per eye on a transparent layer over the picture. Use the runtime's
// mesh (runtime_hand.h) when available. The same joint positions give a hand made of rounded bones otherwise.
class HandRenderer {
  static constexpr int side = 1024;
  XrSwapchain chain{};
  std::vector<XrSwapchainImageOpenGLESKHR> images;
  XrCompositionLayerProjectionView eyes[2]{};
  GLuint program{}, fbo{}, depth{}, vao{};
  GLuint beam{};
  GLint beamStart{}, beamEnd{};
  GLint eyePos{}, rotation{}, frustum{}, segments{};
  GLint useMesh{};
  RuntimeHand models[2];
  uint32_t image = 0;
  bool acquired = false;
  int releasedHand = -1;
  unsigned releasedGeneration = 0;

  // Each instance is a tapered capsule. Three rings per hemisphere round the
  // tips, with independent radii from the runtime for each end of a bone.
  static constexpr auto vertex = R"glsl(#version 300 es
        precision highp float;
        uniform vec3 eye;
        uniform vec4 inversePose;
        uniform vec4 tangents;
        uniform vec4 bones[72];
        uniform bool mesh;
        layout(location=0) in vec3 meshPosition;
        layout(location=1) in vec3 meshNormal;
        layout(location=2) in float meshAccent;
        out vec3 normal;
        out vec3 position;
        out float highlight;
        vec3 rotate(vec3 v) {
            vec3 t = 2.0*cross(inversePose.xyz, v);
            return v + inversePose.w*t + cross(inversePose.xyz,t);
        }
        void fallback() {
            int i = gl_InstanceID*3;
            vec4 a = bones[i], b = bones[i+1];
            highlight = bones[i+2].x;
            // An isolated valid joint uses coincident ends, a sphere.
            vec3 delta = b.xyz-a.xyz;
            vec3 axis = dot(delta,delta) < 1e-8 ? vec3(0,1,0) : normalize(delta);
            vec3 across = normalize(cross(axis, abs(axis.y)<0.9 ? vec3(0,1,0) : vec3(1,0,0)));
            int ring = gl_VertexID / 22 + gl_VertexID % 2;
            float angle = float((gl_VertexID % 22)/2) * 0.62831853;
            vec3 radial = cos(angle)*across + sin(angle)*cross(axis,across);
            float lat = float(ring < 4 ? ring-3 : ring-4) * 0.52359878;
            vec3 n = radial*cos(lat) + axis*sin(lat);
            vec4 endPoint = ring < 4 ? a : b;
            normal = rotate(n);
            position = rotate(endPoint.xyz + n*endPoint.w - eye);
        }
        void main() {
            if (mesh) {
                position = rotate(meshPosition-eye);
                normal = rotate(meshNormal);
                highlight = meshAccent;
            } else fallback();
            float w = -position.z;
            vec2 xy = (2.0*position.xy - w*(tangents.yw+tangents.xz))/(tangents.yw-tangents.xz);
            gl_Position = vec4(xy, 1.02*w-0.0606, w);
        }
    )glsl";
  static constexpr auto fragment = R"glsl(#version 300 es
        precision highp float;
        in vec3 normal;
        in vec3 position;
        in float highlight;
        out vec4 color;
        void main() {
            vec3 n = normalize(normal);
            float rim = pow(1.0-clamp(dot(n,normalize(-position)),0.0,1.0), 2.0);
            float light = max(dot(n,normalize(vec3(-0.3,0.75,0.6))),0.0);
            vec3 base = mix(vec3(0.15,0.19,0.25), vec3(0.76,0.84,0.93), light);
            vec3 tint = mix(base, vec3(0.15,1.0,0.75), highlight);
            float alpha = (0.43+0.42*rim+0.10*highlight)*smoothstep(0.035,0.085,-position.z);
            color = vec4((tint+vec3(0.28,0.5,0.5)*rim)*alpha,alpha);
        }
    )glsl";

  // A ribbon in each eye keeps a constant apparent width, even when
  // the window is moved. Its depth is interpolated in screen space.
  static constexpr auto beamVertex = R"glsl(#version 300 es
        uniform vec3 startPoint, endPoint;
        out vec2 coord;
        void main() {
            vec2 d = endPoint.xy-startPoint.xy;
            float t = float(gl_VertexID / 2);
            float side = float(gl_VertexID % 2)*2.0-1.0;
            vec3 p = mix(startPoint,endPoint,t);
            p.xy += normalize(vec2(-d.y,d.x))*side*(2.6/512.0);
            gl_Position = vec4(p,1.0);
            coord = vec2(side,t);
        }
    )glsl";
  static constexpr auto beamFragment = R"glsl(#version 300 es
        precision highp float;
        in vec2 coord;
        out vec4 color;
        void main() {
            float x = abs(coord.x);
            float core = 1.0-smoothstep(0.15,0.53,x);
            float alpha = (0.52+0.38*core)*(1.0-smoothstep(0.62,1.0,x));
            alpha *= smoothstep(0.0,0.12,coord.y)*(0.72+0.28*coord.y);
            vec3 tint = mix(vec3(0.003,0.022,0.035),vec3(0.19,1.0,0.72),core);
            color = vec4(tint*alpha,alpha);
        }
    )glsl";

  void drawBeam(const XrView &view, const XrVector4f &tangents, XrVector3f a, XrVector3f b) const {
    using W = WindowPlacement;
    const auto q = view.pose.orientation;
    const XrQuaternionf inv{-q.x, -q.y, -q.z, q.w};
    a = W::rotate(inv, W::sub(a, view.pose.position));
    b = W::rotate(inv, W::sub(b, view.pose.position));
    if (b.z >= -.04f) return;
    if (a.z > -.04f) a = W::addScaled(a, W::sub(b, a), (-.04f - a.z) / (b.z - a.z));
    const float l = tangents.x, r = tangents.y, d = tangents.z, u = tangents.w;
    auto project = [&](XrVector3f p) {
      return XrVector3f{(-2 * p.x / p.z - r - l) / (r - l), (-2 * p.y / p.z - u - d) / (u - d),
                        std::min(.999f, 1.02f + .0606f / p.z)};
    };
    a = project(a);
    b = project(b);
    const float x = b.x - a.x, y = b.y - a.y;
    if (!(x * x + y * y > .0001f)) return;  // already inside the reticle
    glUseProgram(beam);
    glUniform3f(beamStart, a.x, a.y, a.z);
    glUniform3f(beamEnd, b.x, b.y, b.z);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUseProgram(program);
  }

  static void shader(GLuint target, GLenum type, const char *source) {
    GLuint id = glCreateShader(type);
    glShaderSource(id, 1, &source, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      char error[512]{};
      glGetShaderInfoLog(id, sizeof(error), nullptr, error);
      throw std::runtime_error(error);
    }
    glAttachShader(target, id);
    glDeleteShader(id);
  }

  static GLuint linkProgram(const char *vs, const char *fs, const char *error) {
    const GLuint id = glCreateProgram();
    shader(id, GL_VERTEX_SHADER, vs);
    shader(id, GL_FRAGMENT_SHADER, fs);
    glLinkProgram(id);
    GLint ok = 0;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok) throw std::runtime_error(error);
    return id;
  }

public:
  bool timedOut = false;
  unsigned outside = 0;
  XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};

  void init(XrInstance instance, XrSession session, XrSpace local, const HandInput &hands) {
    program = linkProgram(vertex, fragment, "Could not link hand shaders");
    beam = linkProgram(beamVertex, beamFragment, "Could not link pointer shaders");
    beamStart = glGetUniformLocation(beam, "startPoint");
    beamEnd = glGetUniformLocation(beam, "endPoint");
    eyePos = glGetUniformLocation(program, "eye");
    rotation = glGetUniformLocation(program, "inversePose");
    frustum = glGetUniformLocation(program, "tangents");
    segments = glGetUniformLocation(program, "bones[0]");
    useMesh = glGetUniformLocation(program, "mesh");
    if (hands.meshEnabled) {
      try {
        auto fetch = proc<PFN_xrGetHandMeshFB>(instance, "xrGetHandMeshFB");
        for (int i = 0; i < 2; ++i) models[i].load(fetch, hands.tracker[i]);
      } catch (const std::runtime_error &) {
        // The optional mesh entry point is missing. Draw capsules from the tracked joints.
      }
    }
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    info.format = GL_SRGB8_ALPHA8;
    info.sampleCount = info.mipCount = info.faceCount = info.arraySize = 1;
    info.width = 2 * side;
    info.height = side;
    XR(xrCreateSwapchain(session, &info, &chain));
    uint32_t n = 0;
    XR(xrEnumerateSwapchainImages(chain, 0, &n, nullptr));
    if (!n) throw std::runtime_error("No hand swapchain images");
    images.resize(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    XR(xrEnumerateSwapchainImages(chain, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data())));
    layer.space = local;
    layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    layer.viewCount = 2;
    layer.views = eyes;
    glGenVertexArrays(1, &vao);
    glGenFramebuffers(1, &fbo);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 2 * side, side);
    // Only the colour image changes when the swapchain rotates.
    GLint previous = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous);
  }

  bool render(XrSession session, XrTime time, const HandInput &input, const XrVector3f *target = nullptr) {
    timedOut = false;
    outside = 0;
    // HandInput samples only the selected tracker. Switching hands cancels the old pose.
    const int hand = input.selected;
    if (!input.tracked[hand]) {
      releasedHand = -1;
      return false;
    }
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    info.displayTime = time;
    info.space = layer.space;
    XrViewState state{XR_TYPE_VIEW_STATE};
    XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t n = 0;
    XR(xrLocateViews(session, &info, &state, 2, &n, views));
    if (n != 2 || !(state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) ||
        !(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
      // A later timeout must not bring back a layer from before tracking was lost.
      releasedHand = -1;
      return false;
    }

    // At most one capsule per finger joint (4 + 4 * 5), three vec4s each in bones.
    GLfloat data[24 * 12];
    int count = 0;
    auto &model = models[hand];
    const auto mesh = model.skin(input, hand, &views);
    const bool hasMesh = mesh == RuntimeHand::Result::Ready;
    if (hasMesh) {
      model.upload();
    } else if (mesh == RuntimeHand::Result::Outside) {
      outside = 1u << hand;
    } else {
      const auto *j = input.joints[hand];
      const auto valid = [&](int k) { return (j[k].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0; };
      auto bone = [&](int a, int b, float scale, float mark = 0.f) {
        auto *p = &data[12 * count++];
        for (int k : {a, b}) {
          auto pos = j[k].pose.position;
          *p++ = pos.x;
          *p++ = pos.y;
          *p++ = pos.z;
          *p++ = std::clamp(j[k].radius, .006f, .018f) * scale;
        }
        p[0] = mark;
        p[1] = p[2] = p[3] = 0.f;
      };
      // Preserve tracked tips when a knuckle drops out. Only bridge
      // positions on the same digit.
      for (int first : {2, 6, 11, 16, 21}) {
        const int tip = first + (first == 2 ? 3 : 4);
        const float accent = first <= 6 ? .32f + .68f * input.strength[hand] : 0;
        const int before = count;
        int previous = -1;
        for (int k = first; k <= tip; ++k) {
          if (!valid(k)) continue;
          if (previous >= 0)
            bone(previous, k, previous == first ? 1.13f : .93f, k == tip ? accent : 0);
          else if (k == first && valid(XR_HAND_JOINT_WRIST_EXT))
            bone(XR_HAND_JOINT_WRIST_EXT, first, 1.05f);
          previous = k;
        }
        if (count == before && previous >= 0) bone(previous, previous, 1.f, previous == tip ? accent : 0);
      }
      if (!count) {
        const int palm = XR_HAND_JOINT_PALM_EXT, wrist = XR_HAND_JOINT_WRIST_EXT;
        if (valid(palm))
          bone(valid(wrist) ? wrist : palm, palm, 1.05f);
        else if (valid(wrist))
          bone(wrist, wrist, 1.f);
      }
    }
    if (!count && !hasMesh && !target) {
      releasedHand = -1;
      return false;
    }
    if (!acquired) {
      XR(xrAcquireSwapchainImage(chain, nullptr, &image));
      acquired = true;
    }
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = 250000;  // 0.25 ms. Never spend the video frame waiting for hands.
    XrResult result = xrWaitSwapchainImage(chain, &wait);
    if (result == XR_TIMEOUT_EXPIRED) {
      // Retry next frame. The beam shares the hand image, so a timeout can retain
      // its last pose too. Keep the tracked hand visible across a missed draw.
      timedOut = true;
      return releasedHand == hand && releasedGeneration == input.poseGeneration;
    }
    XR(result);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, images[image].image, 0);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(program);
    if (count) glUniform4fv(segments, count * 3, data);
    glUniform1i(useMesh, hasMesh);
    for (int i = 0; i < 2; ++i) {
      auto &e = eyes[i];
      e.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
      e.pose = views[i].pose;
      e.fov = views[i].fov;
      e.subImage = {chain, {{i * side, 0}, {side, side}}, 0};
      auto q = e.pose.orientation;
      auto p = e.pose.position;
      const XrVector4f tangents{std::tan(e.fov.angleLeft), std::tan(e.fov.angleRight), std::tan(e.fov.angleDown),
                                std::tan(e.fov.angleUp)};
      if (count || hasMesh) {
        glUniform3f(eyePos, p.x, p.y, p.z);
        glUniform4f(rotation, -q.x, -q.y, -q.z, q.w);
        glUniform4f(frustum, tangents.x, tangents.y, tangents.z, tangents.w);
      }
      glViewport(i * side, 0, side, side);
      if (count) {
        glBindVertexArray(vao);
        for (int ring = 0; ring < 7; ++ring) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 22 * ring, 22, count);
      } else if (hasMesh) {
        glBindVertexArray(model.vao);
        glDrawElements(GL_TRIANGLES, model.count, GL_UNSIGNED_SHORT, nullptr);
      }
      if (target) drawBeam(views[i], tangents, input.rayOrigin, *target);
    }
    GLenum discard = GL_DEPTH_ATTACHMENT;
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &discard);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    XR(xrReleaseSwapchainImage(chain, nullptr));
    acquired = false;
    releasedHand = hand;
    releasedGeneration = input.poseGeneration;
    return true;
  }
};
