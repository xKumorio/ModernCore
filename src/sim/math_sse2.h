// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

namespace mc::sim {

// Replaces GTA:SA 1.0 US hottest x87 collision & matrix/anim math with exact SSE2:
// - ColTriSSE  (ProcessLineTriangle, TestSphereTriangle, ProcessSphereTriangle)
// - ColBoxSSE  (TestSphereBox, CEntity::GetIsTouching, vehicle sphere pair filter)
// - CMatrixSSE (SetRotateX/Y/Z[Only], operator*, MulMatVec, Invert, CrossProduct)
// - AnimMathSSE (CQuaternion::Slerp polynomial sin, RpHAnimIDGetIndex O(1) cache)
void InstallMathSse2();

// Internal split installers called by InstallMathSse2().
void InstallColSse2();
void InstallMatAnimSse2();

} // namespace mc::sim
