#if defined(__ANDROID__) || defined(HXMINIAUDIO_FAKE_HINTS)
#define HXMINIAUDIO_HINTS
#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace
{
#if defined(__ANDROID__) && defined(MA_HAS_AAUDIO)
	typedef int32_t (*GlitchCounter)(void*);

	GlitchCounter glitchCounter()
	{
		static void* library = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
		static GlitchCounter counter = library != NULL ? (GlitchCounter)dlsym(library, "AAudioStream_getXRunCount") : NULL;
		return counter;
	}

	int deviceGlitches(ma_device* device)
	{
		static void* stream = NULL;
		static int counted = 0;
		const GlitchCounter counter = glitchCounter();
		if (counter == NULL || device == NULL || device->pContext == NULL || device->pContext->backend != ma_backend_aaudio || device->aaudio.pStreamPlayback == NULL) return -1;
		const int total = (int)counter(device->aaudio.pStreamPlayback);
		if (total < 0) return -1;
		if (stream != (void*)device->aaudio.pStreamPlayback || total < counted)
		{
			stream = (void*)device->aaudio.pStreamPlayback;
			counted = 0;
		}
		const int fresh = total - counted;
		counted = total;
		return fresh;
	}
#else
	int deviceGlitches(ma_device* device)
	{
		(void)device;
		return -1;
	}
#endif

#if defined(HXMINIAUDIO_HINTS)
	struct AudioHints
	{
		void* manager;
		void* (*getManager)();
		void* (*createSession)(void*, const int32_t*, size_t, int64_t);
		int (*updateTarget)(void*, int64_t);
		int (*report)(void*, int64_t);
		void (*closeSession)(void*);

		std::mutex guard;
		void* session;
		int sessionThread;
		int64_t sessionTarget;
		int failures;
		std::atomic<int> audioThread;
		std::atomic<ma_int64> audioTarget;

		AudioHints() : manager(NULL), session(NULL), sessionThread(0), sessionTarget(0), failures(0), audioThread(0), audioTarget(0)
		{
			void* library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
			if (library == NULL) return;
			getManager = (void* (*)())dlsym(library, "APerformanceHint_getManager");
			createSession = (void* (*)(void*, const int32_t*, size_t, int64_t))dlsym(library, "APerformanceHint_createSession");
			updateTarget = (int (*)(void*, int64_t))dlsym(library, "APerformanceHint_updateTargetWorkDuration");
			report = (int (*)(void*, int64_t))dlsym(library, "APerformanceHint_reportActualWorkDuration");
			closeSession = (void (*)(void*))dlsym(library, "APerformanceHint_closeSession");
			if (getManager != NULL && createSession != NULL && updateTarget != NULL && report != NULL && closeSession != NULL) manager = getManager();
		}
	};

	AudioHints& audioHints()
	{
		static AudioHints hints;
		return hints;
	}

	void hintAudioWork(double budgetMilliseconds, double tookMilliseconds)
	{
		static thread_local int thread = 0;
		AudioHints& hints = audioHints();
		if (hints.manager == NULL) return;
		if (thread == 0) thread = (int)syscall(SYS_gettid);
		hints.audioThread.store(thread, std::memory_order_relaxed);
		hints.audioTarget.store((ma_int64)(budgetMilliseconds * 1000000.0), std::memory_order_relaxed);
		if (!hints.guard.try_lock()) return;
		if (hints.session != NULL && hints.sessionThread == thread && tookMilliseconds > 0) hints.report(hints.session, (int64_t)(tookMilliseconds * 1000000.0) + 1);
		hints.guard.unlock();
	}

	void hintUpdate()
	{
		AudioHints& hints = audioHints();
		const int thread = hints.audioThread.load(std::memory_order_relaxed);
		const int64_t target = hints.audioTarget.load(std::memory_order_relaxed);
		if (hints.manager == NULL || thread == 0 || target <= 0) return;
		if (hints.session != NULL && hints.sessionThread == thread && hints.sessionTarget == target) return;
		if (hints.session == NULL && hints.failures >= 3) return;
		if (hints.session != NULL && hints.sessionThread == thread)
		{
			hints.sessionTarget = target;
			hints.updateTarget(hints.session, target);
			return;
		}
		const int32_t threads[1] = {thread};
		void* created = hints.createSession(hints.manager, threads, 1, target);
		if (created == NULL) hints.failures++;
		void* previous = NULL;
		{
			std::lock_guard<std::mutex> lock(hints.guard);
			previous = hints.session;
			hints.session = created;
			hints.sessionThread = thread;
			hints.sessionTarget = target;
		}
		if (previous != NULL) hints.closeSession(previous);
	}

	void hintStop()
	{
		AudioHints& hints = audioHints();
		void* previous = NULL;
		{
			std::lock_guard<std::mutex> lock(hints.guard);
			previous = hints.session;
			hints.session = NULL;
			hints.sessionThread = 0;
			hints.failures = 0;
		}
		hints.audioThread.store(0);
		if (previous != NULL) hints.closeSession(previous);
	}

	bool hintActive()
	{
		return audioHints().session != NULL;
	}
#else
	void hintAudioWork(double, double) {}

	void hintUpdate() {}

	void hintStop() {}

	bool hintActive()
	{
		return false;
	}
#endif
}
