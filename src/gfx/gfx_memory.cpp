// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx_memory.h"

#include "d3d11_device9.h"
#include "d3d11_formats.h"
#include "d3d11_resources.h"

namespace mc::gfx {

GfxMemory ProxyD3D11Device9::CountGfxMemory()
{
	GfxMemory out;
	AcquireSRWLockShared(&m_liveResLock);
	for (const D11Texture9 *t : m_liveTextures) {
		const D3DFORMAT fmt = t->Format();
		const uint64_t bytes = TextureBytes(t->Width(), t->Height(), t->Levels(),
		                                    [fmt](uint32_t w, uint32_t h) { uint32_t size = 0u; return CalcMipSliceSize(fmt, w, h, size) ? size : 0u; });
		const bool packed = fmt == D3DFMT_DXT1 || fmt == D3DFMT_DXT2 || fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT4 || fmt == D3DFMT_DXT5;
		out.AddTexture(bytes, (t->Usage() & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) != 0u, packed);
	}
	for (const D11VertexBuffer9 *b : m_liveVbs) out.AddBuffer(false, b->Desc().Size, b->CpuData() != nullptr);
	for (const D11IndexBuffer9 *b : m_liveIbs) out.AddBuffer(true, b->Desc().Size, b->CpuData() != nullptr);
	ReleaseSRWLockShared(&m_liveResLock);
	return out;
}

} // namespace mc::gfx
