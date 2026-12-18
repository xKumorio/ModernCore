// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <windows.h>

namespace mc::gfx {

class StaticTextureWork {
public:
	using ConvertFn = void (*)(void *);

	StaticTextureWork() = default;
	StaticTextureWork(const StaticTextureWork &) = delete;
	StaticTextureWork &operator=(const StaticTextureWork &) = delete;
	~StaticTextureWork() { JoinOrCancel(); }

	bool Start(PTP_CALLBACK_ENVIRON env, ConvertFn convert, void *arg)
	{
		m_convert = convert;
		m_arg = arg;
		m_work = CreateThreadpoolWork(Run, this, env);
		if (!m_work) return false;
		SubmitThreadpoolWork(m_work);
		return true;
	}

	bool Ready() const { return m_ready.load(std::memory_order_acquire); }

	void Finish()
	{
		// An urgent upload can do the conversion itself if the pool has not started it.
		JoinOrCancel();
		if (!Ready()) Convert();
	}

private:
	static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void *arg, PTP_WORK)
	{
		static_cast<StaticTextureWork *>(arg)->Convert();
	}

	void Convert()
	{
		m_convert(m_arg);
		m_ready.store(true, std::memory_order_release);
	}

	void JoinOrCancel()
	{
		if (!m_work) return;
		WaitForThreadpoolWorkCallbacks(m_work, TRUE);
		CloseThreadpoolWork(m_work);
		m_work = nullptr;
	}

	PTP_WORK          m_work = nullptr;
	ConvertFn         m_convert = nullptr;
	void             *m_arg = nullptr;
	std::atomic<bool> m_ready{false}; // [Atomic: Worker->RenderThread]
};

} // namespace mc::gfx
