// Quest composites the room behind the receiver. No room pixels are exposed
// to the decoder, the Android video surface, or the DVR.
struct Passthrough {
  XrPassthroughFB feature{};
  XrCompositionLayerPassthroughFB layer{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
  PFN_xrCreatePassthroughFB create{};
  PFN_xrDestroyPassthroughFB destroy{};
  PFN_xrCreatePassthroughLayerFB createLayer{};
  PFN_xrDestroyPassthroughLayerFB destroyLayer{};
  bool supported = false;
  bool failed = false;
  bool recovering = false;

  // Mirrors RoomView. The runtime can temporarily lose room imagery
  // without invalidating an existing layer.
  int status(bool requested) const {
    if (!supported) return 0;
    if (!requested) return 1;
    if (failed) return 3;
    if (recovering) return 4;
    return layer.layerHandle ? 2 : 1;
  }

  void init(XrInstance instance, XrSystemId system) {
    XrSystemPassthroughProperties2FB caps{XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES2_FB};
    XrSystemProperties props{XR_TYPE_SYSTEM_PROPERTIES};
    props.next = &caps;
    if (XR_FAILED(xrGetSystemProperties(instance, system, &props)) ||
        !(caps.capabilities & XR_PASSTHROUGH_CAPABILITY_BIT_FB))
      return;
    try {
      create = proc<PFN_xrCreatePassthroughFB>(instance, "xrCreatePassthroughFB");
      destroy = proc<PFN_xrDestroyPassthroughFB>(instance, "xrDestroyPassthroughFB");
      createLayer = proc<PFN_xrCreatePassthroughLayerFB>(instance, "xrCreatePassthroughLayerFB");
      destroyLayer = proc<PFN_xrDestroyPassthroughLayerFB>(instance, "xrDestroyPassthroughLayerFB");
      layer.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
      layer.space = XR_NULL_HANDLE;
      supported = true;
    } catch (const std::runtime_error &) {
      // Missing entry points leave the room switch unavailable.
    }
  }

  void stop() {
    if (layer.layerHandle) destroyLayer(layer.layerHandle);
    if (feature) destroy(feature);
    layer.layerHandle = XR_NULL_HANDLE;
    feature = XR_NULL_HANDLE;
  }

  void stateChanged(XrPassthroughStateChangedFlagsFB flags) {
    if (flags & XR_PASSTHROUGH_STATE_CHANGED_NON_RECOVERABLE_ERROR_BIT_FB) {
      stop();
      supported = false;
      recovering = false;
    } else if (flags & XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB) {
      stop();
      failed = recovering = false;
    } else if (flags & XR_PASSTHROUGH_STATE_CHANGED_RESTORED_ERROR_BIT_FB) {
      recovering = false;
    } else if (flags & XR_PASSTHROUGH_STATE_CHANGED_RECOVERABLE_ERROR_BIT_FB) {
      recovering = true;
    }
  }

  bool update(XrSession session, bool requested) {
    if (!requested) {
      stop();
      failed = false;
      return false;
    }
    if (!supported || failed) return false;
    if (layer.layerHandle) return true;
    if (recovering) return false;

    XrPassthroughCreateInfoFB info{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
    info.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
    // A failed create can leave its output undefined. Adopt only
    // successful handles, including when the second call fails.
    XrPassthroughFB nextFeature{};
    XrResult r = create(session, &info, &nextFeature);
    if (XR_SUCCEEDED(r)) {
      feature = nextFeature;
      XrPassthroughLayerCreateInfoFB li{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
      li.passthrough = feature;
      li.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
      li.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
      XrPassthroughLayerFB nextLayer{};
      r = createLayer(session, &li, &nextLayer);
      if (XR_SUCCEEDED(r)) layer.layerHandle = nextLayer;
    }
    if (XR_FAILED(r)) {
      stop();
      failed = true;
      return false;
    }
    return true;
  }
};
