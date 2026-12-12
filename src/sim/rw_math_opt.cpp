// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "rw_math_opt.h"

#include "../core/job_system.h"
#include "../core/log.h"
#include "../core/patch.h"

#include <immintrin.h>
#include <intrin.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc::sim {

namespace {

struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };

struct RwMat {
	float rx, ry, rz; uint32_t flags;
	float ux, uy, uz; uint32_t pad1;
	float ax, ay, az; uint32_t pad2;
	float px, py, pz; uint32_t pad3;
};

struct ColLine {
	Vec3  start;
	float pad;
	Vec3  end;
};

struct ColSphere {
	Vec3  center;
	float radius;
};

constexpr uintptr_t kRwV3dLength           = 0x7EDAC0u;
constexpr uintptr_t kRwSqrt                = 0x7EDB30u;
constexpr uintptr_t kRwInvSqrt             = 0x7EDB90u;
constexpr uintptr_t kRwV2dLength           = 0x7EDBF0u;
constexpr uintptr_t kRwV3dTransformPoint   = 0x7EDD60u;
constexpr uintptr_t kRwV3dTransformPoints  = 0x7EDD90u;
constexpr uintptr_t kRwV3dTransformVector  = 0x7EDDC0u;
constexpr uintptr_t kRwV3dTransformVectors = 0x7EDDF0u;
constexpr uintptr_t kRwMatrixMultiply      = 0x7F18B0u;
constexpr uintptr_t kRwFrameSyncLtm        = 0x8097D0u;
constexpr uintptr_t kTestLineSphere        = 0x417470u;
constexpr uintptr_t kCrtFtol2              = 0x821B40u;

bool g_installed = false;

inline int32_t Rel32(const void *from, const void *to)
{
	return static_cast<int32_t>(reinterpret_cast<intptr_t>(to) - (reinterpret_cast<intptr_t>(from) + 5));
}

inline bool SafeMatch(uintptr_t addr, const uint8_t *expect, size_t len)
{
	return IsReadableRange(reinterpret_cast<const void *>(addr), len) &&
	       memcmp(reinterpret_cast<const void *>(addr), expect, len) == 0;
}

inline bool WriteJmp5(uintptr_t addr, const void *target)
{
	uint8_t jmp[5] = { 0xE9u, 0, 0, 0, 0 };
	const int32_t rel = Rel32(reinterpret_cast<const void *>(addr), target);
	memcpy(jmp + 1, &rel, 4);
	return PatchBytes(addr, nullptr, jmp, 5);
}

inline void StoreVec3(float *dst, __m128 v)
{
	_mm_storel_pi(reinterpret_cast<__m64 *>(dst), v);
	_mm_store_ss(dst + 2, _mm_movehl_ps(v, v));
}

inline void CopyRwMatSse2(RwMat *dst, const RwMat *src)
{
	const auto *s = reinterpret_cast<const float *>(src);
	auto *d = reinterpret_cast<float *>(dst);
	const __m128 r0 = _mm_loadu_ps(s + 0);
	const __m128 r1 = _mm_loadu_ps(s + 4);
	const __m128 r2 = _mm_loadu_ps(s + 8);
	const __m128 r3 = _mm_loadu_ps(s + 12);
	_mm_storeu_ps(d + 0, r0);
	_mm_storeu_ps(d + 4, r1);
	_mm_storeu_ps(d + 8, r2);
	_mm_storeu_ps(d + 12, r3);
}

inline void MulRwMatSse2(RwMat *dst, const RwMat *a, const RwMat *b)
{
	if ((a->flags & 0x20000u) != 0u) {
		if (dst != b) CopyRwMatSse2(dst, b);
		return;
	}
	if ((b->flags & 0x20000u) != 0u) {
		if (dst != a) CopyRwMatSse2(dst, a);
		return;
	}

	const __m128 b0 = _mm_loadu_ps(&b->rx);
	const __m128 b1 = _mm_loadu_ps(&b->ux);
	const __m128 b2 = _mm_loadu_ps(&b->ax);
	const __m128 b3 = _mm_loadu_ps(&b->px);

	const __m128 a0 = _mm_loadu_ps(&a->rx);
	const __m128 a1 = _mm_loadu_ps(&a->ux);
	const __m128 a2 = _mm_loadu_ps(&a->ax);
	const __m128 a3 = _mm_loadu_ps(&a->px);

	const __m128 r0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, 0x00), b0),
	                                        _mm_mul_ps(_mm_shuffle_ps(a0, a0, 0x55), b1)),
	                             _mm_mul_ps(_mm_shuffle_ps(a0, a0, 0xAA), b2));
	const __m128 r1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, 0x00), b0),
	                                        _mm_mul_ps(_mm_shuffle_ps(a1, a1, 0x55), b1)),
	                             _mm_mul_ps(_mm_shuffle_ps(a1, a1, 0xAA), b2));
	const __m128 r2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, 0x00), b0),
	                                        _mm_mul_ps(_mm_shuffle_ps(a2, a2, 0x55), b1)),
	                             _mm_mul_ps(_mm_shuffle_ps(a2, a2, 0xAA), b2));
	const __m128 r3 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, 0x00), b0),
	                                        _mm_mul_ps(_mm_shuffle_ps(a3, a3, 0x55), b1)),
	                             _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, 0xAA), b2), b3));

	const uint32_t outFlags = a->flags & b->flags;
	StoreVec3(&dst->rx, r0);
	dst->flags = outFlags;
	StoreVec3(&dst->ux, r1);
	StoreVec3(&dst->ax, r2);
	StoreVec3(&dst->px, r3);
}

float __cdecl HkRwV3dLength(const Vec3 *v)
{
	const float lenSq = v->x * v->x + v->y * v->y + v->z * v->z;
	return (lenSq > 0.0f) ? _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(lenSq))) : 0.0f;
}

float __cdecl HkRwSqrt(float x)
{
	return (x > 0.0f) ? _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x))) : 0.0f;
}

float __cdecl HkRwInvSqrt(float x)
{
	if (x <= 0.0f) return 0.0f;
	return 1.0f / _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x)));
}

float __cdecl HkRwV2dLength(const Vec2 *v)
{
	const float lenSq = v->x * v->x + v->y * v->y;
	return (lenSq > 0.0f) ? _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(lenSq))) : 0.0f;
}

Vec3 *__cdecl HkRwV3dTransformPoint(Vec3 *out, const Vec3 *in, const RwMat *m)
{
	const __m128 vx = _mm_set1_ps(in->x);
	const __m128 vy = _mm_set1_ps(in->y);
	const __m128 vz = _mm_set1_ps(in->z);
	const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, _mm_loadu_ps(&m->rx)),
	                                        _mm_mul_ps(vy, _mm_loadu_ps(&m->ux))),
	                             _mm_add_ps(_mm_mul_ps(vz, _mm_loadu_ps(&m->ax)),
	                                        _mm_loadu_ps(&m->px)));
	StoreVec3(&out->x, r);
	return out;
}

Vec3 *__cdecl HkRwV3dTransformPoints(Vec3 *out, const Vec3 *in, int n, const RwMat *m)
{
	if (n <= 0) return out;
	if (n >= 1024) {
		struct TrPtCtx { Vec3 *out; const Vec3 *in; const RwMat *m; };
		TrPtCtx ctx{ out, in, m };
		JobSystem::Instance().ParallelFor(static_cast<uint32_t>(n), 512u, [](uint32_t b, uint32_t e, void *p) {
			const auto &c = *static_cast<const TrPtCtx *>(p);
			const __m128 r0 = _mm_loadu_ps(&c.m->rx);
			const __m128 r1 = _mm_loadu_ps(&c.m->ux);
			const __m128 r2 = _mm_loadu_ps(&c.m->ax);
			const __m128 r3 = _mm_loadu_ps(&c.m->px);
			for (uint32_t i = b; i < e; ++i) {
				const __m128 vx = _mm_set1_ps(c.in[i].x);
				const __m128 vy = _mm_set1_ps(c.in[i].y);
				const __m128 vz = _mm_set1_ps(c.in[i].z);
				const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, r0), _mm_mul_ps(vy, r1)),
				                             _mm_add_ps(_mm_mul_ps(vz, r2), r3));
				StoreVec3(&c.out[i].x, r);
			}
		}, &ctx);
		return out;
	}
	const __m128 r0 = _mm_loadu_ps(&m->rx);
	const __m128 r1 = _mm_loadu_ps(&m->ux);
	const __m128 r2 = _mm_loadu_ps(&m->ax);
	const __m128 r3 = _mm_loadu_ps(&m->px);
	for (int i = 0; i < n; ++i) {
		const __m128 vx = _mm_set1_ps(in[i].x);
		const __m128 vy = _mm_set1_ps(in[i].y);
		const __m128 vz = _mm_set1_ps(in[i].z);
		const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, r0), _mm_mul_ps(vy, r1)),
		                             _mm_add_ps(_mm_mul_ps(vz, r2), r3));
		StoreVec3(&out[i].x, r);
	}
	return out;
}

Vec3 *__cdecl HkRwV3dTransformVector(Vec3 *out, const Vec3 *in, const RwMat *m)
{
	const __m128 vx = _mm_set1_ps(in->x);
	const __m128 vy = _mm_set1_ps(in->y);
	const __m128 vz = _mm_set1_ps(in->z);
	const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, _mm_loadu_ps(&m->rx)),
	                                        _mm_mul_ps(vy, _mm_loadu_ps(&m->ux))),
	                             _mm_mul_ps(vz, _mm_loadu_ps(&m->ax)));
	StoreVec3(&out->x, r);
	return out;
}

Vec3 *__cdecl HkRwV3dTransformVectors(Vec3 *out, const Vec3 *in, int n, const RwMat *m)
{
	if (n <= 0) return out;
	if (n >= 1024) {
		struct TrVecCtx { Vec3 *out; const Vec3 *in; const RwMat *m; };
		TrVecCtx ctx{ out, in, m };
		JobSystem::Instance().ParallelFor(static_cast<uint32_t>(n), 512u, [](uint32_t b, uint32_t e, void *p) {
			const auto &c = *static_cast<const TrVecCtx *>(p);
			const __m128 r0 = _mm_loadu_ps(&c.m->rx);
			const __m128 r1 = _mm_loadu_ps(&c.m->ux);
			const __m128 r2 = _mm_loadu_ps(&c.m->ax);
			for (uint32_t i = b; i < e; ++i) {
				const __m128 vx = _mm_set1_ps(c.in[i].x);
				const __m128 vy = _mm_set1_ps(c.in[i].y);
				const __m128 vz = _mm_set1_ps(c.in[i].z);
				const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, r0), _mm_mul_ps(vy, r1)),
				                             _mm_mul_ps(vz, r2));
				StoreVec3(&c.out[i].x, r);
			}
		}, &ctx);
		return out;
	}
	const __m128 r0 = _mm_loadu_ps(&m->rx);
	const __m128 r1 = _mm_loadu_ps(&m->ux);
	const __m128 r2 = _mm_loadu_ps(&m->ax);
	for (int i = 0; i < n; ++i) {
		const __m128 vx = _mm_set1_ps(in[i].x);
		const __m128 vy = _mm_set1_ps(in[i].y);
		const __m128 vz = _mm_set1_ps(in[i].z);
		const __m128 r  = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, r0), _mm_mul_ps(vy, r1)),
		                             _mm_mul_ps(vz, r2));
		StoreVec3(&out[i].x, r);
	}
	return out;
}

RwMat *__cdecl HkRwMatrixMultiply(RwMat *dst, const RwMat *a, const RwMat *b)
{
	MulRwMatSse2(dst, a, b);
	return dst;
}

void SyncSubtreeOverflow(uint8_t *frame, uint8_t parentFlags)
{
	while (frame) {
		const uint8_t f = static_cast<uint8_t>(*(frame + 3) | parentFlags);
		if ((f & 4u) != 0u) {
			const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(frame + 4);
			MulRwMatSse2(reinterpret_cast<RwMat *>(frame + 0x50),
			             reinterpret_cast<const RwMat *>(frame + 0x10),
			             reinterpret_cast<const RwMat *>(parent + 0x50));
			*(frame + 3) &= 0xFBu;
		}
		uint8_t *child = *reinterpret_cast<uint8_t **>(frame + 0x98);
		if (child) SyncSubtreeOverflow(child, f);
		frame = *reinterpret_cast<uint8_t **>(frame + 0x9C);
	}
}

void __cdecl HkRwFrameSyncHierarchyLtm(uint8_t *root)
{
	const uint8_t rootFlags = *(root + 3);
	if ((rootFlags & 4u) != 0u) {
		CopyRwMatSse2(reinterpret_cast<RwMat *>(root + 0x50),
		              reinterpret_cast<const RwMat *>(root + 0x10));
	}

	uint8_t *child = *reinterpret_cast<uint8_t **>(root + 0x98);
	if (child) {
		struct FrameWork {
			uint8_t *frame;
			uint8_t  flags;
		};
		FrameWork stack[64];
		int sp = 0;
		stack[sp++] = { child, rootFlags };
		while (sp > 0) {
			const FrameWork cur = stack[--sp];
			uint8_t *f = cur.frame;
			const uint8_t pf = cur.flags;
			while (f) {
				const uint8_t eff = static_cast<uint8_t>(*(f + 3) | pf);
				if ((eff & 4u) != 0u) {
					const uint8_t *parent = *reinterpret_cast<const uint8_t *const *>(f + 4);
					MulRwMatSse2(reinterpret_cast<RwMat *>(f + 0x50),
					             reinterpret_cast<const RwMat *>(f + 0x10),
					             reinterpret_cast<const RwMat *>(parent + 0x50));
					*(f + 3) &= 0xFBu;
				}
				uint8_t *nextChild = *reinterpret_cast<uint8_t **>(f + 0x98);
				uint8_t *sibling   = *reinterpret_cast<uint8_t **>(f + 0x9C);
				if (nextChild) {
					if (sibling) {
						if (sp < 64) {
							stack[sp++] = { sibling, pf };
						} else {
							SyncSubtreeOverflow(sibling, pf);
						}
					}
					f  = nextChild;
					// Recurse directly into child without pushing to stack.
					// Update pf for child's siblings via tail-push if needed:
					if (sp < 64) {
						stack[sp++] = { f, eff };
					} else {
						SyncSubtreeOverflow(f, eff);
					}
					break;
				}
				f = sibling;
			}
		}
	}

	*(root + 3) = static_cast<uint8_t>(rootFlags & 0xFAu);
}

bool __cdecl HkTestLineSphere(const ColLine *line, const ColSphere *sph)
{
	const float dx = line->end.x - line->start.x;
	const float dy = line->end.y - line->start.y;
	const float dz = line->end.z - line->start.z;
	const float a  = dx * dx + dy * dy + dz * dz;

	const float fx = line->start.x - sph->center.x;
	const float fy = line->start.y - sph->center.y;
	const float fz = line->start.z - sph->center.z;
	const float r2 = sph->radius * sph->radius;
	const float f2 = fx * fx + fy * fy + fz * fz;

	// Degenerate zero-length line (exact match to sqrt(a) <= 1e-6f -> a <= 1e-12f).
	if (a <= 1e-12f)
		return f2 <= r2;

	// Quadratic: a*t^2 + 2*bHalf*t + c = 0, testing entry root t = (-bHalf - sqrt(bHalf^2 - a*c)) / a in [0, 1].
	const float bHalf = fx * dx + fy * dy + fz * dz;
	const float c     = f2 - r2;
	const float disc  = bHalf * bHalf - a * c;
	if (disc < 0.0f)
		return false;

	const float root = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(disc)));
	const float num  = -bHalf - root;
	return (num >= 0.0f) && (num <= a);
}

} // namespace

void InstallRwMathOpt()
{
	if (g_installed || !IsGta10US())
		return;
	g_installed = true;

	int hooked = 0;

	static constexpr uint8_t kSigLen3[12] = { 0x8B, 0x44, 0x24, 0x04, 0xD9, 0x40, 0x04, 0xD9, 0x00, 0xD9, 0x40, 0x08 };
	static constexpr uint8_t kSigSqrt[12] = { 0x8B, 0x44, 0x24, 0x04, 0x89, 0x44, 0x24, 0x04, 0x8B, 0x44, 0x24, 0x04 };
	static constexpr uint8_t kSigLen2[12] = { 0x8B, 0x44, 0x24, 0x04, 0xD9, 0x40, 0x04, 0xD9, 0x00, 0xD9, 0xC0, 0xD8 };
	static constexpr uint8_t kSigTrPt[12] = { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x4C, 0x24, 0x08, 0x8B, 0x15, 0x24, 0x7B };
	static constexpr uint8_t kSigTrPs[12] = { 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x4C, 0x24, 0x0C, 0x8B, 0x54, 0x24, 0x08 };
	static constexpr uint8_t kSigMatM[12] = { 0x8B, 0x0D, 0xBC, 0x79, 0xC9, 0x00, 0x8B, 0x54, 0x24, 0x08, 0x53, 0x55 };
	static constexpr uint8_t kSigSync[12] = { 0x55, 0x8B, 0x6C, 0x24, 0x08, 0x33, 0xC0, 0x56, 0x8A, 0x45, 0x03, 0xA8 };
	static constexpr uint8_t kSigLine[12] = { 0x83, 0xEC, 0x1C, 0x8B, 0x4C, 0x24, 0x20, 0xD9, 0x41, 0x10, 0x8B, 0x54 };

	auto tryHook = [&](uintptr_t addr, const uint8_t *sig, size_t len, const void *fn) -> bool {
		if (SafeMatch(addr, sig, len) && WriteJmp5(addr, fn)) {
			++hooked;
			return true;
		}
		return false;
	};

	const bool okLen3 = tryHook(kRwV3dLength,           kSigLen3, sizeof(kSigLen3), reinterpret_cast<const void *>(&HkRwV3dLength));
	const bool okSqrt = tryHook(kRwSqrt,                kSigSqrt, sizeof(kSigSqrt), reinterpret_cast<const void *>(&HkRwSqrt));
	const bool okInvS = tryHook(kRwInvSqrt,             kSigSqrt, sizeof(kSigSqrt), reinterpret_cast<const void *>(&HkRwInvSqrt));
	const bool okLen2 = tryHook(kRwV2dLength,           kSigLen2, sizeof(kSigLen2), reinterpret_cast<const void *>(&HkRwV2dLength));
	const bool okTrP  = tryHook(kRwV3dTransformPoint,   kSigTrPt, sizeof(kSigTrPt), reinterpret_cast<const void *>(&HkRwV3dTransformPoint));
	const bool okTrPs = tryHook(kRwV3dTransformPoints,  kSigTrPs, sizeof(kSigTrPs), reinterpret_cast<const void *>(&HkRwV3dTransformPoints));
	const bool okTrV  = tryHook(kRwV3dTransformVector,  kSigTrPt, sizeof(kSigTrPt), reinterpret_cast<const void *>(&HkRwV3dTransformVector));
	const bool okTrVs = tryHook(kRwV3dTransformVectors, kSigTrPs, sizeof(kSigTrPs), reinterpret_cast<const void *>(&HkRwV3dTransformVectors));
	const bool okMatM = tryHook(kRwMatrixMultiply,      kSigMatM, sizeof(kSigMatM), reinterpret_cast<const void *>(&HkRwMatrixMultiply));
	const bool okSync = tryHook(kRwFrameSyncLtm,        kSigSync, sizeof(kSigSync), reinterpret_cast<const void *>(&HkRwFrameSyncHierarchyLtm));
	const bool okLine = tryHook(kTestLineSphere,        kSigLine, sizeof(kSigLine), reinterpret_cast<const void *>(&HkTestLineSphere));

	// SSE3 fisttp replacement for MSVC 7.1 CRT _ftol2 (0x821B40): 9-byte in-place patch, 0 branches, 0 stalls.
	bool okFtol2 = false;
	int cpuInfo[4] = {};
	__cpuid(cpuInfo, 1);
	if ((cpuInfo[2] & 1) != 0) {
		static constexpr uint8_t kSigFtol2[12] = {
			0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x83, 0xE4, 0xF0, 0xD9, 0xC0, 0xD9
		};
		static constexpr uint8_t kPatchFtol2[9] = {
			0x83, 0xEC, 0x08,       // sub esp, 8
			0xDD, 0x0C, 0x24,       // fisttp qword ptr [esp]
			0x58,                   // pop eax
			0x5A,                   // pop edx
			0xC3                    // ret
		};
		if (SafeMatch(kCrtFtol2, kSigFtol2, sizeof(kSigFtol2)) &&
		    PatchBytes(kCrtFtol2, nullptr, kPatchFtol2, sizeof(kPatchFtol2))) {
			okFtol2 = true;
			++hooked;
		}
	}

	LogInfo("RwMathOpt: %d/12 hooks active (Len=%d/%d Sqrt=%d/%d TrP=%d/%d TrV=%d/%d MatMul=%d FrameLtm=%d LineSph=%d Ftol2=%d)",
	        hooked, okLen3 ? 1 : 0, okLen2 ? 1 : 0, okSqrt ? 1 : 0, okInvS ? 1 : 0,
	        okTrP ? 1 : 0, okTrPs ? 1 : 0, okTrV ? 1 : 0, okTrVs ? 1 : 0,
	        okMatM ? 1 : 0, okSync ? 1 : 0, okLine ? 1 : 0, okFtol2 ? 1 : 0);
}

} // namespace mc::sim
