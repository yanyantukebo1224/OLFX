# iOS / Android implementation parity

This document records platform differences found while reviewing OLFX.md, docs/VRMobile-Frameloader.md, and the current ios/OLFX sources. It is a design and verification guide; it does not claim every Android runtime feature is already available on iOS.

## Current architecture

| Area | Android | iOS |
|---|---|---|
| Game execution | Android app with embedded Monado runtime; APK patching and launch through Android package APIs | Husk is built into OLFX; APK execution uses its translation layer and OLFX OpenXR/VrApi compatibility code |
| OpenXR route | Khronos runtime broker URI selects the pinned runtime, OculusXR, or built-in Monado | No Android-style runtime broker. Husk's loader/linker integration routes game OpenXR calls into OLFX's custom C runtime |
| Head pose | Android documentation describes gyro + accelerometer 3DoF; it explicitly does not claim positional 6DoF | ARKit world tracking supplies 6DoF when available; CoreMotion fallback is rotation-only 3DoF |
| Hand source | Rear camera + MediaPipe; Android service owns camera lifecycle and publishes joints to Monado | ARKit camera frames + Apple Vision VNDetectHumanHandPoseRequest; 2D landmarks are reconstructed into 3D joints and published through the C runtime |
| Depth | Android camera/model path; no universal depth sensor assumption | LiDAR/sceneDepth is optional. The RGB landmark path must continue to work when sceneDepth is unavailable |
| Controller input | Android-specific controller and OpenXR rebinding path | GameController framework, physical input profiles, Joy-Con motion, plus the OLFX phone-controller UDP bridge |
| Compositor / passthrough | Monado compositor and Android graphics/sensor stack | Custom OpenXR C runtime, Vulkan/MoltenVK path, GLES compatibility path, and camera-backed passthrough composition |

## iOS issues addressed on this branch

1. Gyro fallback was incorrectly labelled as 6DoF. The gyro-only path now calls publishHead with sixDoF false, so it cannot accidentally preserve translation as tracked head movement.
2. Hand tracking could leave a frozen pose behind. Turning hands off, stopping tracking, or receiving an ARSession interruption/failure now clears both published OpenXR hands.
3. ARSession interruption recovery. When iOS reports that camera tracking has resumed, OLFX restarts the ARWorldTrackingConfiguration and records a diagnostic state/log.
4. A non-implemented backend was selectable. The iOS UI previously exposed MediaPipe even though the view said it was not implemented. The selectable backend is now explicitly Apple Vision, avoiding a setting that silently stops joint publication.

## Recommended iOS-first follow-up

### Tracking correctness
- Keep ARKit world tracking as the preferred 6DoF source. Never substitute the gyro-only fallback while advertising positional tracking.
- Treat sceneDepth as an optional enhancement, not a startup requirement. Test with it disabled and on devices without LiDAR.
- Add deterministic tests for Vision landmark-to-OpenXR joint ordering, left/right identity through hand crossing, stale-frame expiry, and coordinate transforms for both landscape orientations.
- Track camera-frame timestamps and inference completion timestamps separately. Drop old frames instead of queueing them; keep inference off the main/UI thread.
- Expose a compact in-app diagnostic: ARKit state, camera FPS, Vision inference rate, detected hands, active OpenXR joints, last frame age, and the actual runtime route. Keep it out of the game view by default.

### Controller correctness
- Keep hand tracking and physical controllers as independent OpenXR sources. A Joy-Con pose must not overwrite the hand skeleton.
- Preserve full controller button/axis mappings and report unsupported controls honestly; do not synthesize fake stick or button values from hand gestures.
- Add device tests for single Joy-Con, paired Joy-Cons, ordinary extended gamepads, reconnects, and orientation recentering.

### Runtime / rendering
- Validate OpenXR entry points and extension claims against the functions actually implemented by the iOS runtime. Unsupported extensions should not be advertised as working.
- Exercise both Vulkan/MoltenVK and GLES compatibility paths with a small OpenXR conformance client before testing large Unity/Quest titles.
- Measure frame pacing, swapchain image ownership, lifecycle cleanup, and black-frame recovery independently from game launch success.

## Telegram engineering reference

Telegram X is a useful engineering-structure reference, not a VR runtime to port. Its public repository describes a TDLib-backed client with a distinct native/core dependency and explicit build/validation workflow. OLFX can borrow the general practices:

- Keep platform adapters thin and isolate the shared/native core behind narrow interfaces.
- Serialize stateful background work and avoid blocking UI/render threads.
- Validate native dependencies and build outputs in CI.
- Test platform-specific behavior separately rather than assuming Android and iOS APIs are interchangeable.

No Telegram messaging, TDLib, or Telegram protocol code is needed in OLFX. The relevant reference is the project's modularity and build discipline: https://github.com/TGX-Android/Telegram-X

## Validation status

- Source review and targeted code edits completed.
- iOS device build and runtime behavior are not yet verified by this branch's authoring session. The macOS GitHub Actions workflow should be run before treating the changes as device-validated.
- Required device matrix: iPhone without LiDAR, iPhone with LiDAR, camera permission denied/re-enabled, app background/foreground, ARSession interruption, hands disabled during a running game, and gyro-only mode.
