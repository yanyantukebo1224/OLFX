# iOS finger tracking and Quest compatibility audit

Branch: feat/ios-openxr-parity

This is a source-level audit of the iOS implementation, Android reference path, and the bundled OVRPlugin/OpenXR compatibility shim. It is not a device-validation report.

## 1. Tracking pipeline comparison

### Android
- Camera frames are processed by MediaPipe.
- MediaPipeHandPose receives 21 image landmarks and 21 hand-centred metric world landmarks.
- MediaPipeHandPose converts those landmarks into head-space metres using camera focal lengths, image dimensions, and sensor rotation.
- HandFrameClock normalizes camera timestamps to CLOCK_MONOTONIC and ensures strictly increasing MediaPipe VIDEO timestamps.
- HandImageGeometry accounts for camera rotation, crop, and separate fx/fy focal lengths.
- The Monado driver publishes the 26-joint OpenXR hand set and expires stale samples.

### iOS
- ARKit supplies the camera frame, camera intrinsics, camera-to-world transform, and optional sceneDepth.
- Vision supplies 2D hand landmarks.
- XRBridge estimates depth from known palm spans; a LiDAR sample can replace the estimate when it agrees within the configured tolerance.
- Finger landmarks are lifted onto camera rays with constrained bone lengths, then converted into 26 OpenXR joint positions and estimated orientations.
- A short occlusion window retains the previous pose, then clears the hand.

### Consequence
The Android path has metric per-joint depth from MediaPipe's world landmarks. The current iOS path reconstructs 3D from 2D observations and anthropometric constraints. It can provide usable hand interaction, but it is not equivalent to direct 3D finger sensing. In particular, out-of-plane finger motion and joint rotations can be ambiguous.

## 2. Quest / OVRPlugin compatibility findings

- The iOS runtime advertises XR_EXT_hand_tracking, but its extension list does not currently advertise XR_FB_hand_tracking_aim.
- The OVRPlugin shim has an aim-state path, but it only consumes the XR_FB aim chain when that extension is enabled. Without the extension, PointerPose falls back to the wrist/root pose and aim status flags are absent.
- OVRPlugin GetHandState is implemented from OpenXR joint data and derives finger curl, pinch strengths, and bone rotations.
- GetHandState2 currently returns Unsupported.
- GetSkeleton2 returns a 24-bone neutral bind skeleton with identity rotations and no collider capsules. It is not a live animated skeleton; live rotations are supplied separately through GetHandState.
- The OpenXR joint path currently marks all active joints position/orientation valid and tracked. Since iOS Vision-derived joints can include inferred or low-confidence landmarks, this overstates per-joint tracking certainty.
- The action compatibility layer maps Touch-style trigger and squeeze inputs to pinch and fist estimates, but does not yet provide a full Quest hand-aim interaction profile surface.

## 3. Priority fixes

### P0 — correct OpenXR semantics
1. Validate the hand tracker handle, locate-info, output structure type, joint count, and joint buffer before writing.
2. Set valid/tracked flags truthfully. Distinguish measured/high-confidence joints from inferred joints; do not claim tracked status for every reconstructed joint.
3. Ensure inactive hands clear all flags and return identity orientations.
4. Expire samples using capture timestamps, not only the time the Vision inference finished.
5. Respect requested base space and frame time consistently.

### P1 — Quest hand interaction
1. Implement XR_FB_hand_tracking_aim only if the runtime can provide the complete required semantics.
2. Generate a stable aim pose from palm orientation and index direction, not merely the wrist pose.
3. Compute index/middle/ring/little pinch states and strengths with hysteresis and confidence gating.
4. Map OVRPlugin PointerPose, HandConfidence, FingerConfidences, and Status bits consistently.
5. Add explicit tests for GetHandState, GetSkeleton2, and action-space aim/grip poses.

### P2 — improve finger reconstruction
1. Carry Vision confidence for every landmark through the Swift-to-C boundary.
2. Use confidence-weighted fitting instead of one global confidence threshold.
3. Add per-finger kinematic constraints and temporal prediction without freezing occluded fingers.
4. Calibrate hand scale and camera intrinsics independently; do not let a hand-scale slider silently change all camera-depth estimates.
5. Test palm-facing-camera, palm-away, side-on, crossed hands, partial occlusion, and fast finger motion.

## 4. Acceptance tests

- All 26 OpenXR joints are in the exact XR_HAND_JOINT_EXT order.
- Each active joint has finite position, normalized orientation, and plausible radius.
- Inactive or stale hands have no valid/tracked flags.
- Left/right identity remains stable when hands cross.
- Pinch and finger curl values remain stable near thresholds and do not flicker.
- Quest/OVRPlugin games receive a live hand state and valid aim pose where the relevant API is advertised.
- Physical Joy-Cons remain separate controller sources and do not overwrite hand joints.

## 5. Validation boundary

These findings are from source inspection. No iPhone build, Quest game runtime test, or OpenXR conformance test was run as part of this audit.
