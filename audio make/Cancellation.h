#pragma once
// Cancels a running speech or video task. Every helper program a task starts joins the task's
// Windows job object, so one call stops them all, including any programs they started themselves.
#include <windows.h>
#include <mutex>

class CancelScope
{
public:
	// Call when a new task begins.
	void Reset()
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		requested_ = false;
		if (!job_) job_ = CreateJobObjectW(nullptr, nullptr);
	}

	// Stops the running helper programs; later Start calls fail until Reset.
	void Cancel()
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		requested_ = true;
		if (job_) TerminateJobObject(job_, ERROR_CANCELLED);
	}

	bool Requested()
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		return requested_;
	}

	// Same contract as CreateProcessW.
	BOOL Start(LPCWSTR application, LPWSTR command, BOOL inheritHandles, DWORD flags,
		LPCWSTR directory, STARTUPINFOW* startup, PROCESS_INFORMATION* process)
	{
		const std::lock_guard<std::mutex> lock(mutex_);
		if (requested_)
		{
			SetLastError(ERROR_CANCELLED);
			return FALSE;
		}
		// Suspended until it is in the job, so it cannot start a child outside it
		if (!CreateProcessW(application, command, nullptr, nullptr, inheritHandles, flags | CREATE_SUSPENDED,
			nullptr, directory, startup, process))
			return FALSE;
		if (job_) AssignProcessToJobObject(job_, process->hProcess);
		ResumeThread(process->hThread);
		return TRUE;
	}

private:
	std::mutex mutex_;
	HANDLE job_ = nullptr;
	bool requested_ = false;
};

// The task the current thread is working for; null for setup and download threads.
inline thread_local CancelScope* t_cancelScope = nullptr;

class UseCancelScope
{
public:
	explicit UseCancelScope(CancelScope* scope) : previous_(t_cancelScope) { t_cancelScope = scope; }
	~UseCancelScope() { t_cancelScope = previous_; }
	UseCancelScope(const UseCancelScope&) = delete;
	UseCancelScope& operator=(const UseCancelScope&) = delete;
private:
	CancelScope* previous_;
};

inline bool TaskCancelled()
{
	return t_cancelScope && t_cancelScope->Requested();
}

inline BOOL StartProcess(LPCWSTR application, LPWSTR command, BOOL inheritHandles, DWORD flags,
	LPCWSTR directory, STARTUPINFOW* startup, PROCESS_INFORMATION* process)
{
	if (t_cancelScope)
		return t_cancelScope->Start(application, command, inheritHandles, flags, directory, startup, process);
	return CreateProcessW(application, command, nullptr, nullptr, inheritHandles, flags, nullptr, directory, startup, process);
}
