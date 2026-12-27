#include "framework.h"
#include "Resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <cwctype>
#include <mmsystem.h>
#include <shellapi.h>
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <cstdio>
#include <memory>
#include <new>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include "BatchPlanner.h"
#include <atomic>
#include <filesystem>
#include <thread>
#include "Cancellation.h"
#include "CaptionTimings.h"
#include "Loudness.h"
#include "UiTheme.h"
#include <thread>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winhttp.lib")

// Phase 2B: Memory Mapping Optimization - Reduce memory allocation overhead
class MemoryMappedFile
{
private:
	HANDLE m_fileHandle = INVALID_HANDLE_VALUE;
	HANDLE m_mappingHandle = nullptr;
	void* m_mappedData = nullptr;
	size_t m_fileSize = 0;
	bool m_isValid = false;

public:
	MemoryMappedFile(const std::wstring& path)
	{
		m_fileHandle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
		if (m_fileHandle == INVALID_HANDLE_VALUE)
		{
			return;
		}

		LARGE_INTEGER size;
		if (!GetFileSizeEx(m_fileHandle, &size))
		{
			CloseHandle(m_fileHandle);
			m_fileHandle = INVALID_HANDLE_VALUE;
			return;
		}

		m_fileSize = size.QuadPart;

		m_mappingHandle = CreateFileMappingW(m_fileHandle, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (!m_mappingHandle)
		{
			CloseHandle(m_fileHandle);
			m_fileHandle = INVALID_HANDLE_VALUE;
			return;
		}

		m_mappedData = MapViewOfFile(m_mappingHandle, FILE_MAP_READ, 0, 0, m_fileSize);
		if (!m_mappedData)
		{
			CloseHandle(m_mappingHandle);
			CloseHandle(m_fileHandle);
			m_fileHandle = INVALID_HANDLE_VALUE;
			m_mappingHandle = nullptr;
			return;
		}

		m_isValid = true;
	}

	~MemoryMappedFile()
	{
		if (m_mappedData)
		{
			UnmapViewOfFile(m_mappedData);
			m_mappedData = nullptr;
		}
		if (m_mappingHandle)
		{
			CloseHandle(m_mappingHandle);
			m_mappingHandle = nullptr;
		}
		if (m_fileHandle != INVALID_HANDLE_VALUE)
		{
			CloseHandle(m_fileHandle);
			m_fileHandle = INVALID_HANDLE_VALUE;
		}
	}

	// Prevent copying
	MemoryMappedFile(const MemoryMappedFile&) = delete;
	MemoryMappedFile& operator=(const MemoryMappedFile&) = delete;

	// Allow moving
	MemoryMappedFile(MemoryMappedFile&& other) noexcept
		: m_fileHandle(other.m_fileHandle), m_mappingHandle(other.m_mappingHandle),
		  m_mappedData(other.m_mappedData), m_fileSize(other.m_fileSize), m_isValid(other.m_isValid)
	{
		other.m_fileHandle = INVALID_HANDLE_VALUE;
		other.m_mappingHandle = nullptr;
		other.m_mappedData = nullptr;
		other.m_fileSize = 0;
		other.m_isValid = false;
	}

	MemoryMappedFile& operator=(MemoryMappedFile&& other) noexcept
	{
		if (this != &other)
		{
			// Clean up existing resources
			if (m_mappedData) UnmapViewOfFile(m_mappedData);
			if (m_mappingHandle) CloseHandle(m_mappingHandle);
			if (m_fileHandle != INVALID_HANDLE_VALUE) CloseHandle(m_fileHandle);

			// Move data from other
			m_fileHandle = other.m_fileHandle;
			m_mappingHandle = other.m_mappingHandle;
			m_mappedData = other.m_mappedData;
			m_fileSize = other.m_fileSize;
			m_isValid = other.m_isValid;

			// Clear other
			other.m_fileHandle = INVALID_HANDLE_VALUE;
			other.m_mappingHandle = nullptr;
			other.m_mappedData = nullptr;
			other.m_fileSize = 0;
			other.m_isValid = false;
		}
		return *this;
	}

	bool IsValid() const { return m_isValid; }
	void* GetData() const { return m_mappedData; }
	size_t GetSize() const { return m_fileSize; }
};

// Performance Optimization: Rendering profile settings
enum class RenderProfile
{
	UltraSpeed = 0,  // Maximum speed, lower quality
	Fast = 1,        // Fast encoding, good quality (default)
	Balanced = 2,    // Balanced speed and quality
	Quality = 3      // Maximum quality, slower
};

struct PerformanceSettings
{
	RenderProfile renderProfile = RenderProfile::Fast;
	bool enableGpuAcceleration = true;
	bool enableMemoryOptimization = true;
	bool autoDetectHardware = true;
	int cpuMaxThreads = -1;  // -1 = auto-detect (use all cores)
	bool enableHighPriority = true;
};

namespace
{
	// Performance settings instance
	PerformanceSettings g_performanceSettings;

	// Phase 2A: GPU-CPU Parallel Processing Infrastructure
	enum class TaskType
	{
		Video = 0,  // Video encoding task (GPU)
		Audio = 1   // Audio generation task (CPU)
	};

	struct EncodingTask
	{
		std::wstring taskId;
		TaskType type;
		int priority = 5;  // 1-10, higher = more important
		bool completed = false;
		HRESULT result = E_PENDING;
		void* taskPointer = nullptr;  // Pointer to VideoGenerationTask or AudioGenerationTask
	};

	struct ParallelEncodingQueue
	{
		std::vector<EncodingTask> pendingTasks;
		std::vector<EncodingTask> activeTasks;
		std::mutex queueLock;
		std::condition_variable taskAvailable;
		bool shutdownRequested = false;
	};

	// Performance metrics collection
	struct PerformanceMetrics
	{
		ULONGLONG totalProcessingTimeMs = 0;    // Total time for all processing
		ULONGLONG gpuProcessingTimeMs = 0;      // Time spent in GPU encoding
		ULONGLONG cpuProcessingTimeMs = 0;      // Time spent in CPU encoding
		int tasksCompleted = 0;                 // Number of completed tasks
		int tasksSucceeded = 0;                 // Number of successful tasks
		int tasksFailed = 0;                    // Number of failed tasks
		double averageQueueDepth = 0.0;         // Average queue size during processing
		double peakQueueDepth = 0;              // Maximum queue size observed
		bool parallelProcessingUsed = false;    // Whether parallel processing was enabled
	};

	ParallelEncodingQueue g_encodingQueue;
	PerformanceMetrics g_performanceMetrics;
	volatile bool g_parallelProcessingEnabled = true;

	constexpr int MainEditId = 1001;
	constexpr int RateSliderId = 1002;
	constexpr int GenerateButtonId = 1003;
	constexpr int PreviewButtonId = 1004;
	constexpr int ClearButtonId = 1005;
	constexpr int CharacterCountId = 1006;
	constexpr int StatusLabelId = 1007;
	constexpr int RateValueId = 1008;
	constexpr int PiperButtonId = 1009;
	constexpr int ModelButtonId = 1010;
	constexpr int FfmpegButtonId = 1011;
	constexpr int ImagesButtonId = 1012;
	constexpr int VideoButtonId = 1013;
	constexpr int BackgroundAudioButtonId = 1014;
	constexpr int SpeechEngineComboId = 1015;
	constexpr int PreviewVideoButtonId = 1016;
	constexpr int PodcastModeId = 1017;
	constexpr int HostVoiceComboId = 1018;
	constexpr int GuestVoiceComboId = 1019;
	constexpr int HostEngineComboId = 1020;
	constexpr int GuestEngineComboId = 1021;
	constexpr int KokoroSetupButtonId = 1022;
	constexpr int WhisperSetupButtonId = 1023;
	constexpr int AudioProgressTimerId = 1;
	constexpr WPARAM MaxScriptCharacters = 2000000;
	constexpr size_t MaxVideoScenes = 1000;
	constexpr size_t SceneSelectionBufferCharacters = 1048576;
	constexpr DWORD CommDlgBufferTooSmallError = 0x3003;
	constexpr UINT AudioStatusMessage = WM_APP + 1;
	constexpr UINT AudioCompleteMessage = WM_APP + 2;
	constexpr UINT DownloadStatusMessage = WM_APP + 3;
	constexpr UINT VoiceDownloadCompleteMessage = WM_APP + 4;
	constexpr UINT VideoCompleteMessage = WM_APP + 5;
	constexpr UINT VideoProgressMessage = WM_APP + 6;
	constexpr UINT KokoroSetupCompleteMessage = WM_APP + 7;
	constexpr UINT KokoroProgressMessage = WM_APP + 8;
	constexpr UINT WhisperSetupCompleteMessage = WM_APP + 9;
	constexpr UINT KokoroCpuFallbackPromptMessage = WM_APP + 10;
	constexpr UINT FfmpegSetupCompleteMessage = WM_APP + 11;
	constexpr UINT SongCompleteMessage = WM_APP + 12;
	constexpr UINT KinyarwandaSetupCompleteMessage = WM_APP + 13;
	constexpr UINT VideoNarrationDoneMessage = WM_APP + 14;
	constexpr DWORD KinyarwandaEngineSelection = 25;
	constexpr UINT AutosaveTimerId = 2;

	struct VideoScene
	{
		std::wstring path;
		bool isVideo = false;
		double brightness = 0.0;
		double zoom = 1.0;
		double trimStartSeconds = 0.0;
		double trimEndSeconds = 0.0;
	};

	struct AudioTrack
	{
		std::wstring path;
		double volume = 0.15;
		double delaySeconds = 0.0;
		double fadeInSeconds = 1.0;
		double fadeOutSeconds = 2.0;
	};

	struct QueuedVideoExport
	{
		std::wstring outputPath;
		std::wstring ffmpegExecutable;
		std::wstring wavPath;
		std::wstring narration;
		std::vector<VideoScene> scenes;
		std::vector<double> sceneTimingWeights;
		std::wstring backgroundAudioPath;
		std::vector<AudioTrack> additionalAudioTracks;
		std::wstring titleText;
		std::wstring customCaptionPath;
		std::wstring transition = L"fade";
		bool transitionsEnabled = true;
		int captionFontSize = 26;
		int captionMarginV = 60;
		int captionColor = 0;
		bool cleanupWavAfterExport = false;
		int videoFormat = 0;
		double musicVolume = 0.06;
		bool normalizeAudio = true;
		bool fadeMusic = true;
	};

	HINSTANCE g_instance = nullptr;
	HWND g_editor = nullptr;
	HWND g_rateSlider = nullptr;
	HWND g_voiceLabel = nullptr;
	HWND g_piperButton = nullptr;
	HWND g_modelCombo = nullptr;
	HWND g_ffmpegButton = nullptr;
	std::vector<std::wstring> g_availableVoiceModels;
	HWND g_imagesButton = nullptr;
	HWND g_videoButton = nullptr;
	HWND g_backgroundAudioButton = nullptr;
	HWND g_speechEngineCombo = nullptr;
	HWND g_podcastModeCheck = nullptr;
	HWND g_hostVoiceLabel = nullptr;
	HWND g_hostVoiceCombo = nullptr;
	HWND g_guestVoiceLabel = nullptr;
	HWND g_guestVoiceCombo = nullptr;
	HWND g_hostEngineLabel = nullptr;
	HWND g_hostEngineCombo = nullptr;
	HWND g_guestEngineLabel = nullptr;
	HWND g_guestEngineCombo = nullptr;
	HWND g_toolsStatusLabel = nullptr;
	HWND g_toolsSection = nullptr;
	HWND g_podcastSection = nullptr;
	HWND g_kokoroSetupButton = nullptr;
	HWND g_whisperSetupButton = nullptr;
	HWND g_previewVideoButton = nullptr;
	HWND g_audioProgress = nullptr;
	ULONGLONG g_audioGenerationStart = 0;
	bool g_audioGenerationUsesKokoro = false;
	bool g_audioGenerationUsesOpenVino = false;
	int g_kokoroProgressCurrent = 0;
	int g_kokoroProgressTotal = 0;
	std::wstring g_piperExecutable;
	std::wstring g_voiceModelPath;
	std::wstring g_ffmpegExecutable;
	std::wstring g_singingEngineExecutable;
	std::wstring g_backgroundAudioPath;
	std::vector<AudioTrack> g_additionalAudioTracks;
	std::wstring g_titleText;
	std::wstring g_customCaptionPath;
	std::wstring g_videoTransition = L"fade";
	bool g_videoTransitionsEnabled = true;
	int g_captionFontSize = 26;
	int g_captionMarginV = 60;
	int g_captionColor = 0;
	std::vector<VideoScene> g_videoScenes;
	std::wstring g_lastNarration;
	HWND g_generateButton = nullptr;
	HWND g_previewButton = nullptr;
	HWND g_clearButton = nullptr;
	HWND g_characterCount = nullptr;
	HWND g_statusLabel = nullptr;
	HWND g_rateValue = nullptr;
	HFONT g_uiFont = nullptr;
	HFONT g_titleFont = nullptr;
	HFONT g_headingFont = nullptr;
	std::wstring g_lastAudioPath;
	std::wstring g_lastVideoPath;
	std::vector<double> g_sceneTimingWeights;
	std::vector<QueuedVideoExport> g_exportQueue;
	size_t g_exportQueueIndex = 0;
	bool g_exportQueueRunning = false;
	bool g_queueUseHardware = true;
	int g_videoFormat = 0;
	bool g_editorDirty = false;
	std::wstring g_voicePreviewPath;
	double g_musicVolume = 0.22;
	bool g_normalizeAudio = true;
	bool g_fadeMusic = true;
	std::wstring g_compatibleConfigModelPath;
	std::wstring g_compatibleConfigPath;
	bool g_audioGenerationRunning = false;
	bool g_songGenerationRunning = false;
	bool g_videoGenerationRunning = false;
	bool g_voiceDownloadRunning = false;
	bool g_ffmpegSetupRunning = false;
	bool g_kokoroSetupRunning = false;
	bool g_kinyarwandaSetupRunning = false;
	bool g_whisperSetupRunning = false;
	DWORD g_speechEngineSelection = 0;
	bool g_podcastMode = false;
	DWORD g_hostVoiceSelection = 0;
	DWORD g_guestVoiceSelection = 3;
	DWORD g_hostEngineSelection = 1;
	DWORD g_guestEngineSelection = 1;
	bool g_lastAudioPodcastMode = false;
	DWORD g_lastAudioHostVoice = 0;
	DWORD g_lastAudioGuestVoice = 3;
	DWORD g_lastAudioHostEngine = 1;
	DWORD g_lastAudioGuestEngine = 1;
	bool g_videoNarrationGeneration = false;
	std::wstring g_videoWavPath;    // narration WAV the running video export reads
	std::wstring g_audioOutputPath; // WAV the running audio or song task writes
	std::wstring g_videoStatus;     // latest video progress, shown beside audio progress
	CancelScope g_speechCancel;     // audio and song generation
	CancelScope g_videoCancel;      // video export, including the narration it generates
	ULONGLONG g_speechStartedAt = 0;
	ULONGLONG g_videoStartedAt = 0;
	HWND g_cancelButton = nullptr;
	constexpr int CancelButtonId = 1090;
	const HRESULT CancelledResult = HRESULT_FROM_WIN32(ERROR_CANCELLED);

	// One speech job (audio, song or video narration) and one video export may run together.
	bool SpeechBusy()
	{
		return g_audioGenerationRunning || g_videoNarrationGeneration;
	}

	bool SameFile(const std::wstring& first, const std::wstring& second)
	{
		return !first.empty() && _wcsicmp(first.c_str(), second.c_str()) == 0;
	}
	void RefreshVoiceModelDropdown();
	void UpdateVideoButtons();

	struct FfmpegSetupTask
	{
		HWND owner = nullptr;
		HRESULT result = E_FAIL;
		std::wstring executable;
		std::wstring failedStep;
	};

	struct KokoroSetupTask
	{
		HWND owner = nullptr;
		bool useOpenVino = false;
		int openVinoModel = 1;
		HRESULT result = E_FAIL;
		std::wstring failedStep;
		std::wstring errorDetail;
	};

	struct WhisperSetupTask
	{
		HWND owner = nullptr;
		HRESULT result = E_FAIL;
		std::wstring failedStep;
	};

	struct KinyarwandaSetupTask
	{
		HWND owner = nullptr;
		HRESULT result = E_FAIL;
		std::wstring failedStep;
		std::wstring errorDetail;
	};

	struct VoiceDownloadTask
	{
		HWND owner = nullptr;
		std::wstring voice;
		std::wstring relativePath;
		std::wstring modelPath;
		std::wstring configPath;
		HRESULT result = E_FAIL;
		ULONGLONG expectedSize = 0;
	};

	LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
	void LayoutControls(HWND window);
	bool ReadWaveDuration(const std::wstring& path, double& duration);
	void UpdateToolsStatus();
	bool KokoroRuntimeReady(bool useOpenVino = false, int openVinoModel = 1);
	bool KinyarwandaRuntimeReady();
	void InstallKinyarwanda(HWND owner);
	bool WhisperRuntimeReady();
	HRESULT RunKokoro(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		const std::wstring& voice, int rate, std::wstring& failedStep, std::wstring& errorDetail,
		bool useCpu = false, bool useOpenVino = false, int openVinoModel = 1,
		bool podcastMode = false, const std::wstring& hostVoice = L"af_sarah",
		const std::wstring& guestVoice = L"am_michael", const std::wstring& langCode = L"en-us");
	HRESULT RunKinyarwanda(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		int rate, std::wstring& failedStep, std::wstring& errorDetail);
	HRESULT RunPodcastSpeech(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		const std::wstring& piperExecutable, const std::wstring& voiceModelPath, int rate,
		DWORD hostEngine, DWORD guestEngine, DWORD hostVoice, DWORD guestVoice,
		std::wstring& failedStep, std::wstring& errorDetail);

	void SetControlFont(HWND control)
	{
		SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), TRUE);
	}

	HWND CreateTextControl(HWND parent, const wchar_t* text, DWORD style, int id)
	{
		HWND control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | style,
			0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_instance, nullptr);
		SetControlFont(control);
		return control;
	}

	bool IsKokoroSelection(int selection)
	{
		return selection > 0 && selection < static_cast<int>(KinyarwandaEngineSelection);
	}

	bool SelectedKokoroIsUK()
	{
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		return (selection >= 5 && selection < 9) || (selection >= 13 && selection < 17) || (selection >= 21 && selection < 25);
	}

	const wchar_t* SelectedKokoroLanguageCode()
	{
		return SelectedKokoroIsUK() ? L"en-gb" : L"en-us";
	}

	int SelectedKokoroVoiceIndex()
	{
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		// Map combo box indices to voice indices 0-3
		// Structure: Piper(0) + US(1-4) + UK(5-8) + OpenVINO INT8 US(9-12) + UK(13-16) + OpenVINO FP16 US(17-20) + UK(21-24) + Kinyarwanda(25)

		if (selection >= 21) return selection - 21;  // OpenVINO FP16: index 21-24 → 0-3
		if (selection >= 17) return selection - 17;  // OpenVINO FP16: index 17-20 → 0-3
		if (selection >= 13) return selection - 13;  // OpenVINO INT8: index 13-16 → 0-3
		if (selection >= 9)  return selection - 9;   // OpenVINO INT8: index 9-12 → 0-3
		if (selection >= 5)  return selection - 5;   // DirectML UK: index 5-8 → 0-3
		if (selection >= 1)  return selection - 1;   // DirectML US: index 1-4 → 0-3
		return -1;
	}

	bool SelectedKokoroUsesOpenVino()
	{
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		return (selection >= 9 && selection < 13) || (selection >= 17 && selection < 21) || (selection >= 25 && selection < 29);
	}

	int SelectedKokoroOpenVinoModel()
	{
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		if (selection >= 21) return 2;
		if (selection >= 13) return 1;
		if (selection >= 9) return 2;
		return 1;
	}

	const wchar_t* SelectedKokoroVoice()
	{
		static const wchar_t* usVoices[] = { L"af_sarah", L"af_bella", L"af_nicole", L"am_michael" };
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));

		// Map combo box indices to voice indices, handling UK gender mapping
		// UK voices: James (male #0), Madison (female #1), Alice (female #2), Charlie (male #3)
		int voiceIndex = SelectedKokoroVoiceIndex();

		// For UK voices, map to appropriate gender-matching US voice
		if (SelectedKokoroIsUK())
		{
			// James (index 0, male) and Charlie (index 3, male) → use am_michael (index 3)
			// Madison (index 1, female) → use af_sarah (index 0)
			// Alice (index 2, female) → use af_bella (index 1)
			static const int ukToUsMapping[] = { 3, 0, 1, 3 };  // Maps UK voice indices to US voice indices
			voiceIndex = ukToUsMapping[voiceIndex];
		}

		return voiceIndex >= 0 && voiceIndex < ARRAYSIZE(usVoices) ? usVoices[voiceIndex] : L"af_sarah";
	}

	const wchar_t* PodcastVoiceId(DWORD selection)
	{
		static const wchar_t* usVoices[] = { L"af_sarah", L"af_bella", L"af_nicole", L"am_michael" };

		// First 4 selections are US voices (Sarah, Bella, Nicole, Michael)
		if (selection < ARRAYSIZE(usVoices)) return usVoices[selection];

		// Next 4 selections are UK voices (James, Madison, Alice, Charlie)
		// Map UK voices to gender-matching US voices:
		// James (male) → am_michael (index 3)
		// Madison (female) → af_sarah (index 0)
		// Alice (female) → af_bella (index 1)
		// Charlie (male) → am_michael (index 3)
		if (selection < ARRAYSIZE(usVoices) * 2)
		{
			static const int ukToUsMapping[] = { 3, 0, 1, 3 };  // Maps UK voice indices to US voice indices
			return usVoices[ukToUsMapping[selection - ARRAYSIZE(usVoices)]];
		}

		return usVoices[0];
	}

	const wchar_t* LanguageCodeFromVoiceId(const wchar_t* voiceId)
	{
		if (!voiceId) return L"en-us";
		return (voiceId[0] == L'g' && voiceId[1] == L'b') ? L"en-gb" : L"en-us";
	}

	bool PodcastEngineReady(DWORD engine)
	{
		if (engine == 0)
			return !g_piperExecutable.empty() && GetFileAttributesW(g_piperExecutable.c_str()) != INVALID_FILE_ATTRIBUTES &&
				!g_voiceModelPath.empty() && GetFileAttributesW(g_voiceModelPath.c_str()) != INVALID_FILE_ATTRIBUTES;
			if (engine == 1) return KokoroRuntimeReady(false, 1);
			if (engine == 2) return KokoroRuntimeReady(true, 1);
			if (engine == 3) return KokoroRuntimeReady(true, 2);
		return false;
	}

	void UpdateSpeechEngineLabel()
	{
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		if (selection == static_cast<int>(KinyarwandaEngineSelection))
		{
			const bool ready = KinyarwandaRuntimeReady();
			SetWindowTextW(g_voiceLabel, ready
				? L"Kinyarwanda MMS ready (CPU; non-commercial license)"
				: L"Install Kinyarwanda MMS from Help (CPU; non-commercial license)");
			if (g_kokoroSetupButton) SetWindowTextW(g_kokoroSetupButton, ready ? L"Kinyarwanda ready" : L"Install Kinyarwanda...");
		}
		else if (IsKokoroSelection(selection))
		{
			if (g_kokoroSetupButton) SetWindowTextW(g_kokoroSetupButton, L"Set up Kokoro...");
			const bool useOpenVino = SelectedKokoroUsesOpenVino();
			const int openVinoModel = SelectedKokoroOpenVinoModel();
			SetWindowTextW(g_voiceLabel, KokoroRuntimeReady(useOpenVino, openVinoModel)
				? (useOpenVino ? (openVinoModel == 2 ? L"OpenVINO FP16 GPU ready" : L"OpenVINO INT8 GPU ready") : L"DirectML ready")
				: (useOpenVino ? (openVinoModel == 2 ? L"Install OpenVINO FP16 from Help" : L"Install OpenVINO INT8 from Help") : L"Install Kokoro DirectML from Help"));
		}
		else if (!g_voiceModelPath.empty())
		{
			if (g_kokoroSetupButton) SetWindowTextW(g_kokoroSetupButton, L"Set up Kokoro...");
			const size_t slash = g_voiceModelPath.find_last_of(L"\\/");
			SetWindowTextW(g_voiceLabel,
				(slash == std::wstring::npos ? g_voiceModelPath : g_voiceModelPath.substr(slash + 1)).c_str());
		}
		else
		{
			if (g_kokoroSetupButton) SetWindowTextW(g_kokoroSetupButton, L"Set up Kokoro...");
			SetWindowTextW(g_voiceLabel, L"Use Set up Piper to locate the engine, then choose its voice model.");
		}
	}

	std::wstring ReadCurrentScript()
	{
		const int length = GetWindowTextLengthW(g_editor);
		if (length <= 0) return {};
		std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
		GetWindowTextW(g_editor, buffer.data(), static_cast<int>(buffer.size()));
		return buffer.data();
	}

	bool IsSongSectionMarker(const std::wstring& line)
	{
		const size_t first = line.find_first_not_of(L" \t\r");
		const size_t last = line.find_last_not_of(L" \t\r");
		if (first == std::wstring::npos || last <= first || line[first] != L'[' || line[last] != L']') return false;
		std::wstring marker = line.substr(first, last - first + 1);
		std::transform(marker.begin(), marker.end(), marker.begin(), [](wchar_t character) { return static_cast<wchar_t>(towlower(character)); });
		static const wchar_t* markers[] = {
			L"[intro]", L"[verse]", L"[pre-chorus]", L"[chorus]", L"[post-chorus]", L"[hook]",
			L"[refrain]", L"[bridge]", L"[break]", L"[interlude]", L"[instrumental]", L"[final chorus]", L"[outro]"
		};
		if (std::any_of(std::begin(markers), std::end(markers), [&marker](const wchar_t* candidate) { return marker == candidate; }))
			return true;
		if (marker.size() > 8 && marker.rfind(L"[verse ", 0) == 0)
			return std::all_of(marker.begin() + 7, marker.end() - 1, [](wchar_t character) { return iswdigit(character) != 0; });
		return false;
	}

	bool ContainsSongSection(const std::wstring& script)
	{
		std::wistringstream scriptLines(script);
		std::wstring line;
		while (std::getline(scriptLines, line))
		{
			if (IsSongSectionMarker(line)) return true;
		}
		return false;
	}

	std::wstring MakeSpokenText(const std::wstring& script)
	{
		std::wistringstream scriptLines(script);
		std::wstring spokenText;
		std::wstring scriptLine;
		while (std::getline(scriptLines, scriptLine))
		{
			if (IsSongSectionMarker(scriptLine)) continue;
			if (scriptLine.rfind(L"## ", 0) == 0) scriptLine.erase(0, 3);
			if (!spokenText.empty()) spokenText += L"\n";
			spokenText += scriptLine;
		}
		return spokenText;
	}

	void UpdatePodcastControls()
	{
		const int visibility = g_podcastMode ? SW_SHOW : SW_HIDE;
		ShowWindow(g_hostVoiceLabel, visibility);
		ShowWindow(g_hostVoiceCombo, visibility);
		ShowWindow(g_guestVoiceLabel, visibility);
		ShowWindow(g_guestVoiceCombo, visibility);
		ShowWindow(g_hostEngineLabel, visibility);
		ShowWindow(g_hostEngineCombo, visibility);
		ShowWindow(g_guestEngineLabel, visibility);
		ShowWindow(g_guestEngineCombo, visibility);
		ShowWindow(g_podcastSection, visibility);
		EnableWindow(g_hostVoiceCombo, g_hostEngineSelection != 0);
		EnableWindow(g_guestVoiceCombo, g_guestEngineSelection != 0);
		if (g_podcastMode)
			SetWindowTextW(g_voiceLabel, L"Podcast speakers can use Piper or Kokoro independently.");
	}

	void UpdateVideoButtons()
	{
		const bool hasAudio = !g_lastAudioPath.empty() &&
			GetFileAttributesW(g_lastAudioPath.c_str()) != INVALID_FILE_ATTRIBUTES;
		const std::wstring script = ReadCurrentScript();
		const bool scriptHasText = script.find_first_not_of(L" \t\r\n") != std::wstring::npos;
		const bool podcastSettingsMatch = !g_podcastMode ||
			(g_lastAudioHostVoice == g_hostVoiceSelection && g_lastAudioGuestVoice == g_guestVoiceSelection &&
			 g_lastAudioHostEngine == g_hostEngineSelection && g_lastAudioGuestEngine == g_guestEngineSelection);
		const bool canReuseAudio = hasAudio && (script.empty() || script == g_lastNarration) &&
			g_lastAudioPodcastMode == g_podcastMode && podcastSettingsMatch;
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		const bool useKokoro = IsKokoroSelection(selection);
		const bool useKinyarwanda = selection == static_cast<int>(KinyarwandaEngineSelection);
		const bool useOpenVino = useKokoro && SelectedKokoroUsesOpenVino();
		const int openVinoModel = useOpenVino ? SelectedKokoroOpenVinoModel() : 1;
		const bool engineReady = g_podcastMode ? (PodcastEngineReady(g_hostEngineSelection) && PodcastEngineReady(g_guestEngineSelection)) :
			(useKinyarwanda ? KinyarwandaRuntimeReady() :
				(useKokoro ? KokoroRuntimeReady(useOpenVino, openVinoModel) :
					(!g_piperExecutable.empty() && !g_voiceModelPath.empty())));
		// While audio is being generated, a video can still be made from a saved WAV it is not overwriting
		const bool reuseSavedAudio = canReuseAudio && !(g_audioGenerationRunning && SameFile(g_lastAudioPath, g_audioOutputPath));
		const bool ready = !g_videoGenerationRunning && !g_ffmpegExecutable.empty() &&
			!g_videoScenes.empty() && (reuseSavedAudio || (scriptHasText && engineReady && !SpeechBusy()));
		EnableWindow(g_videoButton, ready);
		EnableWindow(g_previewVideoButton, ready);
	}

	ULONGLONG CurrentFileTime()
	{
		FILETIME now{};
		GetSystemTimeAsFileTime(&now);
		return (static_cast<ULONGLONG>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
	}

	// Removes a half-written output, but leaves a file this task never touched.
	void DeleteIfWrittenSince(const std::wstring& path, ULONGLONG since)
	{
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return;
		const ULONGLONG written = (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) |
			data.ftLastWriteTime.dwLowDateTime;
		if (written >= since) DeleteFileW(path.c_str());
	}

	void UpdateCharacterCount()
	{
		if (g_cancelButton) EnableWindow(g_cancelButton, g_audioGenerationRunning || g_videoGenerationRunning);
		UpdateToolsStatus();
		const int length = GetWindowTextLengthW(g_editor);
		wchar_t text[64]{};
		swprintf_s(text, L"%d characters", length);
		SetWindowTextW(g_characterCount, text);
		const bool songDraft = !g_podcastMode && ContainsSongSection(ReadCurrentScript());
		SetWindowTextW(g_generateButton, songDraft ? L"Spoken demo" : L"Generate WAV");
		const int selection = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		const bool usesKokoro = IsKokoroSelection(selection);
		const bool useKinyarwanda = selection == static_cast<int>(KinyarwandaEngineSelection);
		const bool useOpenVino = usesKokoro && SelectedKokoroUsesOpenVino();
		const int openVinoModel = useOpenVino ? SelectedKokoroOpenVinoModel() : 1;
		const bool engineReady = g_podcastMode ? (PodcastEngineReady(g_hostEngineSelection) && PodcastEngineReady(g_guestEngineSelection)) :
			(useKinyarwanda ? KinyarwandaRuntimeReady() :
				(usesKokoro ? KokoroRuntimeReady(useOpenVino, openVinoModel) :
					(!g_piperExecutable.empty() && !g_voiceModelPath.empty())));
		EnableWindow(g_generateButton, !SpeechBusy() && length > 0 && engineReady);
		UpdateVideoButtons();
	}

	void UpdateToolsStatus()
	{
		if (!g_toolsStatusLabel) return;
		const bool piperRuntimeReady = !g_piperExecutable.empty() && GetFileAttributesW(g_piperExecutable.c_str()) != INVALID_FILE_ATTRIBUTES;
		const bool piperVoiceReady = !g_voiceModelPath.empty() && GetFileAttributesW(g_voiceModelPath.c_str()) != INVALID_FILE_ATTRIBUTES &&
			GetFileAttributesW((g_voiceModelPath + L".json").c_str()) != INVALID_FILE_ATTRIBUTES;
		const bool directMlReady = KokoroRuntimeReady(false, 1);
		const bool openVinoInt8Ready = KokoroRuntimeReady(true, 1);
		const bool openVinoFp16Ready = KokoroRuntimeReady(true, 2);
		const bool kinyarwandaReady = KinyarwandaRuntimeReady();
		const bool ffmpegReady = !g_ffmpegExecutable.empty() && GetFileAttributesW(g_ffmpegExecutable.c_str()) != INVALID_FILE_ATTRIBUTES;
		const bool singingReady = !g_singingEngineExecutable.empty() && GetFileAttributesW(g_singingEngineExecutable.c_str()) != INVALID_FILE_ATTRIBUTES;
		wchar_t summary[768]{};
		const bool kokoroReady = directMlReady || openVinoInt8Ready || openVinoFp16Ready;
		std::wstring ready, missing;
		auto add = [&](const wchar_t* name, bool isReady)
		{
			std::wstring& list = isReady ? ready : missing;
			list += (list.empty() ? L"" : L",  ") + std::wstring(name);
		};
		add(L"Piper", piperRuntimeReady && piperVoiceReady);
		add(L"Kokoro", kokoroReady);
		add(L"Kinyarwanda", kinyarwandaReady);
		add(L"FFmpeg (video)", ffmpegReady);
		add(L"Whisper (captions)", WhisperRuntimeReady());
		add(L"ACE Music (singing)", singingReady);
		const bool installing = g_voiceDownloadRunning || g_kokoroSetupRunning || g_kinyarwandaSetupRunning ||
			g_ffmpegSetupRunning || g_whisperSetupRunning;
		swprintf_s(summary, L"Ready:  %s%s\nNot set up:  %s", ready.empty() ? L"nothing yet" : ready.c_str(),
			installing ? L"    (installing...)" : L"", missing.empty() ? L"nothing" : missing.c_str());
		SetWindowTextW(g_toolsStatusLabel, summary);
	}

	void SetStatus(const wchar_t* message)
	{
		SetWindowTextW(g_statusLabel, message);
		UpdateWindow(g_statusLabel);
	}

	void StartAudioProgress(HWND owner)
	{
		g_audioGenerationStart = GetTickCount64();
		SendMessageW(g_audioProgress, PBM_SETMARQUEE, TRUE, 40);
		ShowWindow(g_audioProgress, SW_SHOW);
		SetTimer(owner, AudioProgressTimerId, 1000, nullptr);
	}

	void StopAudioProgress(HWND owner)
	{
		KillTimer(owner, AudioProgressTimerId);
		SendMessageW(g_audioProgress, PBM_SETMARQUEE, FALSE, 0);
		ShowWindow(g_audioProgress, SW_HIDE);
	}

	void UpdateAudioProgressStatus()
	{
		const ULONGLONG elapsedSeconds = (GetTickCount64() - g_audioGenerationStart) / 1000;
		const unsigned long long hours = elapsedSeconds / 3600;
		const unsigned long long minutes = (elapsedSeconds / 60) % 60;
		const unsigned long long seconds = elapsedSeconds % 60;
		wchar_t status[128]{};
		if (g_audioGenerationUsesKokoro && g_kokoroProgressTotal > 0)
		{
			const int percent = (g_kokoroProgressCurrent * 100) / g_kokoroProgressTotal;
			const wchar_t* backend = g_audioGenerationUsesOpenVino ? L"Kokoro OpenVINO GPU" : L"Kokoro DirectML";
			if (hours > 0)
				swprintf_s(status, L"%s: %d%% (%d/%d batches) | %llu:%02llu:%02llu elapsed", backend, percent,
					g_kokoroProgressCurrent, g_kokoroProgressTotal, hours, minutes, seconds);
			else
				swprintf_s(status, L"%s: %d%% (%d/%d batches) | %02llu:%02llu elapsed", backend, percent,
					g_kokoroProgressCurrent, g_kokoroProgressTotal, minutes, seconds);
		}
		else if (g_songGenerationRunning && hours > 0)
			swprintf_s(status, L"Generating sung song... %llu:%02llu:%02llu elapsed", hours, minutes, seconds);
		else if (g_songGenerationRunning)
			swprintf_s(status, L"Generating sung song... %02llu:%02llu elapsed", minutes, seconds);
		else if (hours > 0)
			swprintf_s(status, L"Generating audio... %llu:%02llu:%02llu elapsed", hours, minutes, seconds);
		else
			swprintf_s(status, L"Generating audio... %02llu:%02llu elapsed", minutes, seconds);
		if (g_videoGenerationRunning && !g_videoStatus.empty())
		{
			wchar_t elapsed[64]{};
			if (g_audioGenerationUsesKokoro && g_kokoroProgressTotal > 0)
				swprintf_s(elapsed, L"Speech %d%%, %02llu:%02llu", (g_kokoroProgressCurrent * 100) / g_kokoroProgressTotal,
					hours * 60 + minutes, seconds);
			else
				swprintf_s(elapsed, L"Speech %02llu:%02llu", hours * 60 + minutes, seconds);
			SetStatus((std::wstring(elapsed) + L"  |  " + g_videoStatus).c_str());
			return;
		}
		SetStatus(status);
	}

	std::wstring ReadSetting(HKEY key, const wchar_t* name)
	{
		DWORD type = 0;
		DWORD byteCount = 0;
		if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &byteCount) != ERROR_SUCCESS ||
			type != REG_SZ || byteCount < sizeof(wchar_t))
		{
			return {};
		}

		std::wstring value(byteCount / sizeof(wchar_t), L'\0');
		if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(value.data()), &byteCount) != ERROR_SUCCESS)
		{
			return {};
		}
		value.resize(wcsnlen_s(value.c_str(), value.size()));
		return value;
	}

	void LoadSettings()
	{
		HKEY key = nullptr;
		if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\AudioMake", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
		{
			return;
		}
		g_piperExecutable = ReadSetting(key, L"PiperExecutable");
		g_voiceModelPath = ReadSetting(key, L"VoiceModel");
		g_ffmpegExecutable = ReadSetting(key, L"FfmpegExecutable");
		g_singingEngineExecutable = ReadSetting(key, L"SingingEngineExecutable");
		g_backgroundAudioPath = ReadSetting(key, L"BackgroundAudio");
		g_lastVideoPath = ReadSetting(key, L"LastVideoPath");
		DWORD podcastMode = 0;
		DWORD podcastModeSize = sizeof(podcastMode);
		if (RegQueryValueExW(key, L"PodcastMode", nullptr, nullptr, reinterpret_cast<LPBYTE>(&podcastMode), &podcastModeSize) == ERROR_SUCCESS)
			g_podcastMode = podcastMode != 0;
		DWORD hostVoice = 0;
		DWORD hostVoiceSize = sizeof(hostVoice);
		if (RegQueryValueExW(key, L"PodcastHostVoice", nullptr, nullptr, reinterpret_cast<LPBYTE>(&hostVoice), &hostVoiceSize) == ERROR_SUCCESS && hostVoice <= 3)
			g_hostVoiceSelection = hostVoice;
		DWORD guestVoice = 3;
		DWORD guestVoiceSize = sizeof(guestVoice);
		if (RegQueryValueExW(key, L"PodcastGuestVoice", nullptr, nullptr, reinterpret_cast<LPBYTE>(&guestVoice), &guestVoiceSize) == ERROR_SUCCESS && guestVoice <= 3)
			g_guestVoiceSelection = guestVoice;
		DWORD hostEngine = 1;
		DWORD hostEngineSize = sizeof(hostEngine);
		if (RegQueryValueExW(key, L"PodcastHostEngine", nullptr, nullptr, reinterpret_cast<LPBYTE>(&hostEngine), &hostEngineSize) == ERROR_SUCCESS && hostEngine <= 3)
			g_hostEngineSelection = hostEngine;
		DWORD guestEngine = 1;
		DWORD guestEngineSize = sizeof(guestEngine);
		if (RegQueryValueExW(key, L"PodcastGuestEngine", nullptr, nullptr, reinterpret_cast<LPBYTE>(&guestEngine), &guestEngineSize) == ERROR_SUCCESS && guestEngine <= 3)
			g_guestEngineSelection = guestEngine;
		DWORD engineSelection = 0;
		DWORD engineSelectionSize = sizeof(engineSelection);
		if (RegQueryValueExW(key, L"SpeechEngine", nullptr, nullptr,
			reinterpret_cast<LPBYTE>(&engineSelection), &engineSelectionSize) == ERROR_SUCCESS && engineSelection <= KinyarwandaEngineSelection)
		{
			g_speechEngineSelection = engineSelection;
		}
		DWORD videoFormat = 0;
		DWORD videoFormatSize = sizeof(videoFormat);
		if (RegQueryValueExW(key, L"VideoFormat", nullptr, nullptr,
			reinterpret_cast<LPBYTE>(&videoFormat), &videoFormatSize) == ERROR_SUCCESS && videoFormat <= 2)
		{
			g_videoFormat = static_cast<int>(videoFormat);
		}
		DWORD normalizeAudio = 1;
		DWORD normalizeAudioSize = sizeof(normalizeAudio);
		if (RegQueryValueExW(key, L"NormalizeAudio", nullptr, nullptr,
			reinterpret_cast<LPBYTE>(&normalizeAudio), &normalizeAudioSize) == ERROR_SUCCESS)
		{
			g_normalizeAudio = normalizeAudio != 0;
		}
		DWORD musicVolumePercent = 6;
		DWORD musicVolumeSize = sizeof(musicVolumePercent);
		if (RegQueryValueExW(key, L"MusicVolumePercent", nullptr, nullptr,
			reinterpret_cast<LPBYTE>(&musicVolumePercent), &musicVolumeSize) == ERROR_SUCCESS &&
			(musicVolumePercent == 6 || musicVolumePercent == 15))
		{
			g_musicVolume = static_cast<double>(musicVolumePercent) / 100.0;
		}
		DWORD fadeMusic = 1;
		DWORD fadeMusicSize = sizeof(fadeMusic);
		if (RegQueryValueExW(key, L"FadeMusic", nullptr, nullptr,
			reinterpret_cast<LPBYTE>(&fadeMusic), &fadeMusicSize) == ERROR_SUCCESS)
		{
			g_fadeMusic = fadeMusic != 0;
		}
		RegCloseKey(key);
		if (!g_piperExecutable.empty() && GetFileAttributesW(g_piperExecutable.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_piperExecutable.clear();
		}
		if (!g_voiceModelPath.empty() && GetFileAttributesW(g_voiceModelPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_voiceModelPath.clear();
		}
		if (!g_ffmpegExecutable.empty() && GetFileAttributesW(g_ffmpegExecutable.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_ffmpegExecutable.clear();
		}
		if (!g_singingEngineExecutable.empty() && GetFileAttributesW(g_singingEngineExecutable.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_singingEngineExecutable.clear();
		}
		if (!g_backgroundAudioPath.empty() && GetFileAttributesW(g_backgroundAudioPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_backgroundAudioPath.clear();
		}
		if (!g_lastVideoPath.empty() && GetFileAttributesW(g_lastVideoPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_lastVideoPath.clear();
		}
	}

	bool SaveSettings(HWND owner)
	{
		HKEY key = nullptr;
		DWORD disposition = 0;
		LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\AudioMake", 0, nullptr,
			REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, &disposition);
		if (status == ERROR_SUCCESS)
		{
			const DWORD executableBytes = static_cast<DWORD>((g_piperExecutable.size() + 1) * sizeof(wchar_t));
			const DWORD modelBytes = static_cast<DWORD>((g_voiceModelPath.size() + 1) * sizeof(wchar_t));
			const DWORD ffmpegBytes = static_cast<DWORD>((g_ffmpegExecutable.size() + 1) * sizeof(wchar_t));
			const DWORD singingEngineBytes = static_cast<DWORD>((g_singingEngineExecutable.size() + 1) * sizeof(wchar_t));
			const DWORD backgroundAudioBytes = static_cast<DWORD>((g_backgroundAudioPath.size() + 1) * sizeof(wchar_t));
			const DWORD lastVideoBytes = static_cast<DWORD>((g_lastVideoPath.size() + 1) * sizeof(wchar_t));
			status = RegSetValueExW(key, L"SpeechEngine", 0, REG_DWORD,
				reinterpret_cast<const BYTE*>(&g_speechEngineSelection), sizeof(g_speechEngineSelection));
			if (status == ERROR_SUCCESS)
			{
				const DWORD podcastMode = g_podcastMode ? 1 : 0;
				status = RegSetValueExW(key, L"PodcastMode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&podcastMode), sizeof(podcastMode));
			}
			if (status == ERROR_SUCCESS)
				status = RegSetValueExW(key, L"PodcastHostVoice", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&g_hostVoiceSelection), sizeof(g_hostVoiceSelection));
			if (status == ERROR_SUCCESS)
				status = RegSetValueExW(key, L"PodcastGuestVoice", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&g_guestVoiceSelection), sizeof(g_guestVoiceSelection));
			if (status == ERROR_SUCCESS)
				status = RegSetValueExW(key, L"PodcastHostEngine", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&g_hostEngineSelection), sizeof(g_hostEngineSelection));
			if (status == ERROR_SUCCESS)
				status = RegSetValueExW(key, L"PodcastGuestEngine", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&g_guestEngineSelection), sizeof(g_guestEngineSelection));
			if (status == ERROR_SUCCESS)
			{
				const DWORD videoFormat = static_cast<DWORD>(g_videoFormat);
				status = RegSetValueExW(key, L"VideoFormat", 0, REG_DWORD,
					reinterpret_cast<const BYTE*>(&videoFormat), sizeof(videoFormat));
			}
			if (status == ERROR_SUCCESS)
			{
				const DWORD normalizeAudio = g_normalizeAudio ? 1 : 0;
				status = RegSetValueExW(key, L"NormalizeAudio", 0, REG_DWORD,
					reinterpret_cast<const BYTE*>(&normalizeAudio), sizeof(normalizeAudio));
			}
			if (status == ERROR_SUCCESS)
			{
				const DWORD musicVolumePercent = static_cast<DWORD>(g_musicVolume * 100.0);
				status = RegSetValueExW(key, L"MusicVolumePercent", 0, REG_DWORD,
					reinterpret_cast<const BYTE*>(&musicVolumePercent), sizeof(musicVolumePercent));
			}
			if (status == ERROR_SUCCESS)
			{
				const DWORD fadeMusic = g_fadeMusic ? 1 : 0;
				status = RegSetValueExW(key, L"FadeMusic", 0, REG_DWORD,
					reinterpret_cast<const BYTE*>(&fadeMusic), sizeof(fadeMusic));
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"PiperExecutable", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_piperExecutable.c_str()), executableBytes);
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"VoiceModel", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_voiceModelPath.c_str()), modelBytes);
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"FfmpegExecutable", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_ffmpegExecutable.c_str()), ffmpegBytes);
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"SingingEngineExecutable", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_singingEngineExecutable.c_str()), singingEngineBytes);
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"BackgroundAudio", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_backgroundAudioPath.c_str()), backgroundAudioBytes);
			}
			if (status == ERROR_SUCCESS)
			{
				status = RegSetValueExW(key, L"LastVideoPath", 0, REG_SZ,
					reinterpret_cast<const BYTE*>(g_lastVideoPath.c_str()), lastVideoBytes);
			}
			RegCloseKey(key);
		}
		if (status != ERROR_SUCCESS)
		{
			MessageBoxW(owner, L"App settings could not be saved. You may need to select your tools and files again next time.",
				L"Could not save settings", MB_OK | MB_ICONWARNING);
			return false;
		}
		return true;
	}

	std::wstring HResultMessage(HRESULT result)
	{
		wchar_t* systemMessage = nullptr;
		const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
			FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(result), 0,
			reinterpret_cast<LPWSTR>(&systemMessage), 0, nullptr);
		std::wstring message = length && systemMessage ? systemMessage : L"The speech engine returned an error.";
		if (systemMessage)
		{
			LocalFree(systemMessage);
		}
		while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' '))
		{
			message.pop_back();
		}
		return message;
	}

	bool ChooseOutputPath(HWND owner, std::wstring& path, const wchar_t* defaultName = L"speech.wav")
	{
		wchar_t fileName[MAX_PATH]{};
		wcscpy_s(fileName, ARRAYSIZE(fileName), defaultName);
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Wave audio (*.wav)\0*.wav\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.lpstrDefExt = L"wav";
		dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetSaveFileNameW(&dialog))
		{
			const DWORD error = CommDlgExtendedError();
			if (error != 0)
			{
				MessageBoxW(owner, L"The save dialog could not be opened.", L"audio make", MB_OK | MB_ICONERROR);
			}
			return false;
		}

		path = fileName;
		if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".wav") != 0)
		{
			path += L".wav";
		}
		return true;
	}

	std::wstring GetDownloadDirectory()
	{
		wchar_t localAppData[MAX_PATH]{};
		const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, ARRAYSIZE(localAppData));
		if (length == 0 || length >= ARRAYSIZE(localAppData))
		{
			return {};
		}
		const std::wstring root = std::wstring(localAppData) + L"\\AudioMake";
		if (!CreateDirectoryW(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			return {};
		}
		const std::wstring downloads = root + L"\\downloads";
		if (!CreateDirectoryW(downloads.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			return {};
		}
		return downloads;
	}

	std::wstring GetKokoroDirectory()
	{
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty())
		{
			return {};
		}
		const std::wstring folder = downloads + L"\\kokoro";
		if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			return {};
		}
		return folder;
	}

	std::wstring GetKinyarwandaDirectory()
	{
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty()) return {};
		const std::wstring folder = downloads + L"\\kinyarwanda";
		if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
		return folder;
	}

	std::wstring GetKokoroOpenVinoModelDirectory(const std::wstring& folder, int model)
	{
		return folder + (model == 2 ? L"\\openvino-fp16" : L"\\openvino-int8");
	}

	std::wstring GetWhisperDirectory()
	{
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty())
		{
			return {};
		}
		const std::wstring folder = downloads + L"\\whisper";
		if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			return {};
		}
		return folder;
	}

	void PostDownloadStatus(HWND owner, const wchar_t* message)
	{
		auto* status = new (std::nothrow) std::wstring(message);
		if (status && !PostMessageW(owner, DownloadStatusMessage, 0, reinterpret_cast<LPARAM>(status)))
		{
			delete status;
		}
	}

	HRESULT DownloadHttpsFile(HWND owner, const wchar_t* url, const std::wstring& destination, const wchar_t* description)
	{
		URL_COMPONENTS parts{};
		parts.dwStructSize = sizeof(parts);
		parts.dwSchemeLength = static_cast<DWORD>(-1);
		parts.dwHostNameLength = static_cast<DWORD>(-1);
		parts.dwUrlPathLength = static_cast<DWORD>(-1);
		parts.dwExtraInfoLength = static_cast<DWORD>(-1);
		if (!WinHttpCrackUrl(url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
		{
			return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
		}

		const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
		std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
		if (parts.dwExtraInfoLength > 0)
		{
			path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
		}
		HINTERNET session = WinHttpOpen(L"AudioMake/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session)
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		WinHttpSetTimeouts(session, 15000, 15000, 30000, 30000);
		HINTERNET connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
		HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr,
			WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
		HRESULT result = request ? S_OK : HRESULT_FROM_WIN32(GetLastError());
		if (SUCCEEDED(result) && !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
			WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
		{
			result = HRESULT_FROM_WIN32(GetLastError());
		}
		if (SUCCEEDED(result) && !WinHttpReceiveResponse(request, nullptr))
		{
			result = HRESULT_FROM_WIN32(GetLastError());
		}
		DWORD statusCode = 0;
		DWORD statusSize = sizeof(statusCode);
		if (SUCCEEDED(result) && (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) || statusCode != 200))
		{
			result = HRESULT_FROM_WIN32(statusCode ? ERROR_FILE_NOT_FOUND : GetLastError());
		}

		ULONGLONG totalBytes = 0;
		DWORD totalSize = sizeof(totalBytes);
		if (SUCCEEDED(result) && WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64,
			WINHTTP_HEADER_NAME_BY_INDEX, &totalBytes, &totalSize, WINHTTP_NO_HEADER_INDEX) == FALSE)
		{
			totalBytes = 0;
		}

		const std::wstring partialPath = destination + L".part";
		HANDLE file = INVALID_HANDLE_VALUE;
		if (SUCCEEDED(result))
		{
			file = CreateFileW(partialPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
				FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
			}
		}
		ULONGLONG receivedBytes = 0;
		ULONGLONG lastProgress = 0;
		std::vector<BYTE> buffer(64 * 1024);
		while (SUCCEEDED(result))
		{
			DWORD bytesRead = 0;
			if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead))
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
			if (bytesRead == 0)
			{
				break;
			}
			DWORD bytesWritten = 0;
			if (!WriteFile(file, buffer.data(), bytesRead, &bytesWritten, nullptr) || bytesWritten != bytesRead)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
			receivedBytes += bytesWritten;
			const ULONGLONG progress = totalBytes > 0 ? (receivedBytes * 100) / totalBytes : receivedBytes / (1024 * 1024);
			if (progress != lastProgress)
			{
				wchar_t status[160]{};
				if (totalBytes > 0)
				{
					swprintf_s(status, L"Downloading %s: %llu%%", description,
						static_cast<unsigned long long>(progress));
				}
				else
				{
					swprintf_s(status, L"Downloading %s: %llu MB", description,
						static_cast<unsigned long long>(progress));
				}
				PostDownloadStatus(owner, status);
				lastProgress = progress;
			}
		}
		if (file != INVALID_HANDLE_VALUE)
		{
			if (!FlushFileBuffers(file) && SUCCEEDED(result))
			{
				result = HRESULT_FROM_WIN32(GetLastError());
			}
			CloseHandle(file);
		}
		if (request) WinHttpCloseHandle(request);
		if (connection) WinHttpCloseHandle(connection);
		WinHttpCloseHandle(session);

		if (SUCCEEDED(result) && receivedBytes == 0)
		{
			result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		if (SUCCEEDED(result) && !MoveFileExW(partialPath.c_str(), destination.c_str(),
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			result = HRESULT_FROM_WIN32(GetLastError());
		}
		if (FAILED(result))
		{
			DeleteFileW(partialPath.c_str());
		}
		return result;
	}

	std::wstring PowerShellQuote(const std::wstring& value)
	{
		std::wstring escaped = L"'";
		for (wchar_t character : value)
		{
			escaped += character;
			if (character == static_cast<wchar_t>(0x27))
			{
				escaped += static_cast<wchar_t>(0x27);
			}
		}
		escaped += L"'";
		return escaped;
	}

	std::wstring QuoteWindowsArgument(const std::wstring& argument)
	{
		std::wstring quoted = L"\"";
		size_t backslashes = 0;
		for (wchar_t character : argument)
		{
			if (character == L'\\')
			{
				++backslashes;
			}
			else if (character == L'\"')
			{
				quoted.append(backslashes * 2 + 1, L'\\');
				quoted += character;
				backslashes = 0;
			}
			else
			{
				quoted.append(backslashes, L'\\');
				quoted += character;
				backslashes = 0;
			}
		}
		quoted.append(backslashes * 2, L'\\');
		quoted += L'\"';
		return quoted;
	}

	HRESULT RunPowerShellScript(HWND owner, const std::wstring& script, const wchar_t* statusMessage)
	{
		wchar_t systemDirectory[MAX_PATH]{};
		const UINT length = GetSystemDirectoryW(systemDirectory, ARRAYSIZE(systemDirectory));
		if (length == 0 || length >= ARRAYSIZE(systemDirectory))
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		const std::wstring executable = std::wstring(systemDirectory) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
		const std::wstring command = QuoteWindowsArgument(executable) +
			L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command " + QuoteWindowsArgument(script);
		std::vector<wchar_t> mutableCommand(command.begin(), command.end());
		mutableCommand.push_back(L'\0');
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		PROCESS_INFORMATION process{};
		if (!StartProcess(executable.c_str(), mutableCommand.data(), FALSE, CREATE_NO_WINDOW,
			nullptr, &startup, &process))
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		PostMessageW(owner, AudioStatusMessage, 0, reinterpret_cast<LPARAM>(statusMessage));
		const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
		DWORD exitCode = 0;
		const BOOL gotExitCode = GetExitCodeProcess(process.hProcess, &exitCode);
		const DWORD error = GetLastError();
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (waitResult != WAIT_OBJECT_0 || !gotExitCode)
		{
			return HRESULT_FROM_WIN32(error);
		}
		if (exitCode == 0)
		{
			return S_OK;
		}
		return exitCode <= 0xFFFF ? HRESULT_FROM_WIN32(exitCode) : E_FAIL;
	}

	HRESULT ExtractZip(HWND owner, const std::wstring& archive, const std::wstring& destination)
	{
		if (!CreateDirectoryW(destination.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		const std::wstring script = L"$ErrorActionPreference='Stop'; Expand-Archive -LiteralPath " +
			PowerShellQuote(archive) + L" -DestinationPath " + PowerShellQuote(destination) + L" -Force";
		return RunPowerShellScript(owner, script, L"Extracting downloaded package...");
	}

	HRESULT CreateLegacyPiperConfig(HWND owner, const std::wstring& modelPath, std::wstring& compatibleConfigPath)
	{
		if (g_compatibleConfigModelPath == modelPath &&
			!g_compatibleConfigPath.empty() &&
			GetFileAttributesW(g_compatibleConfigPath.c_str()) != INVALID_FILE_ATTRIBUTES)
		{
			compatibleConfigPath = g_compatibleConfigPath;
			return S_OK;
		}

		const std::wstring folder = GetDownloadDirectory();
		if (folder.empty())
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		const std::wstring sourceConfigPath = modelPath + L".json";
		compatibleConfigPath = folder + L"\\piper-voice-compat.json";
		DeleteFileW(compatibleConfigPath.c_str());
		const std::wstring script = L"$ErrorActionPreference='Stop'; $json=[System.IO.File]::ReadAllText(" +
			PowerShellQuote(sourceConfigPath) + L",[System.Text.Encoding]::UTF8); " +
			L"$map=[regex]::Match($json,'\"phoneme_id_map\"\\s*:\\s*\\{(?<body>[^{}]*)\\}'); " +
			L"if(!$map.Success){throw 'Voice config has no phoneme_id_map'}; " +
			L"$entries=[regex]::Matches($map.Groups['body'].Value,'(?<space>\\s*)\"(?<key>(?:\\\\.|[^\"\\\\])*)\"\\s*:\\s*\\[(?<ids>[^\\]]*)\\]\\s*,?'); " +
			L"$kept=New-Object 'System.Collections.Generic.List[string]'; " +
			L"foreach($entry in $entries){$decoded=(ConvertFrom-Json -InputObject ('[\"'+$entry.Groups['key'].Value+'\"]'))[0];" +
			L"$count=0;for($i=0;$i -lt $decoded.Length;$i++){if([char]::IsHighSurrogate($decoded[$i])){$i++};$count++};" +
			L"if($count -eq 1){$kept.Add(('\"'+$entry.Groups['key'].Value+'\":['+$entry.Groups['ids'].Value+']'))}}; " +
			L"if($kept.Count -eq 0){throw 'Voice config has no compatible phoneme keys'}; " +
			L"$json=$json.Remove($map.Groups['body'].Index,$map.Groups['body'].Length).Insert($map.Groups['body'].Index,[string]::Join(',',$kept)); " +
			L"[System.IO.File]::WriteAllText(" + PowerShellQuote(compatibleConfigPath) +
			L",$json,[System.Text.UTF8Encoding]::new($false))";
		const HRESULT result = RunPowerShellScript(owner, script, L"Preparing this voice for the installed Piper version...");
		if (SUCCEEDED(result))
		{
			g_compatibleConfigModelPath = modelPath;
			g_compatibleConfigPath = compatibleConfigPath;
		}
		return result;
	}

	bool FindNamedFile(const std::wstring& folder, const wchar_t* fileName, std::wstring& resultPath)
	{
		const std::wstring pattern = folder + L"\\*";
		WIN32_FIND_DATAW entry{};
		HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
		if (search == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		bool found = false;
		do
		{
			if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0)
			{
				continue;
			}
			const std::wstring child = folder + L"\\" + entry.cFileName;
			if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			{
				if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 && FindNamedFile(child, fileName, resultPath))
				{
					found = true;
					break;
				}
			}
			else if (_wcsicmp(entry.cFileName, fileName) == 0)
			{
				resultPath = child;
				found = true;
				break;
			}
		} while (FindNextFileW(search, &entry));
		FindClose(search);
		return found;
	}

	void CollectVoiceModels(const std::wstring& folder)
	{
		const std::wstring pattern = folder + L"\\*";
		WIN32_FIND_DATAW entry{};
		HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
		if (search == INVALID_HANDLE_VALUE)
		{
			return;
		}
		do
		{
			if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0)
			{
				continue;
			}
			const std::wstring child = folder + L"\\" + entry.cFileName;
			if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			{
				continue;
			}
			const size_t extensionStart = wcslen(entry.cFileName) >= 5
				? wcslen(entry.cFileName) - 5 : 0;
			if (extensionStart > 0 && _wcsicmp(entry.cFileName + extensionStart, L".onnx") == 0 &&
				GetFileAttributesW((child + L".json").c_str()) != INVALID_FILE_ATTRIBUTES &&
				std::none_of(g_availableVoiceModels.begin(), g_availableVoiceModels.end(),
					[&child](const std::wstring& existing) { return _wcsicmp(existing.c_str(), child.c_str()) == 0; }))
			{
				g_availableVoiceModels.push_back(child);
			}
		} while (FindNextFileW(search, &entry));
		FindClose(search);
	}

	// Performance optimization helper: Get optimal FFmpeg encoder options based on render profile
	std::wstring GetOptimalEncoderOptions(bool isGpuEncoder, RenderProfile profile = RenderProfile::Fast)
	{
		if (isGpuEncoder)
		{
			// H.264 Quick Sync GPU encoding with optimized settings per profile
			switch (profile)
			{
			case RenderProfile::UltraSpeed:
				// Maximum speed: preset 7 (fastest), quality 23 (lower), minimal look-ahead
				return L"-c:v h264_qsv -preset 7 -global_quality 23 -look_ahead 0 -async_depth 1 -a53cc 0";

			case RenderProfile::Fast:
				// Fast with good quality: preset 6, quality 20, reduced look-ahead
				return L"-c:v h264_qsv -preset 6 -global_quality 20 -look_ahead 0 -async_depth 4";

			case RenderProfile::Balanced:
				// Balanced speed/quality: preset 5, quality 18, standard look-ahead
				return L"-c:v h264_qsv -preset 5 -global_quality 18 -look_ahead 1 -async_depth 4";

			case RenderProfile::Quality:
				// Maximum quality: preset 1 (slower), quality 15 (better), full look-ahead
				return L"-c:v h264_qsv -preset 1 -global_quality 15 -look_ahead 1 -async_depth 8";

			default:
				return L"-c:v h264_qsv -preset 5 -global_quality 18";
			}
		}
		else
		{
			// H.264 libx264 CPU encoding with optimized settings per profile
			switch (profile)
			{
			case RenderProfile::UltraSpeed:
				// Maximum speed: ultrafast preset, reduced B-frames, all CPU cores
				return L"-c:v libx264 -preset ultrafast -crf 20 -threads 0 -bf 0 -b_strategy 0";

			case RenderProfile::Fast:
				// Fast with good quality: fast preset, some B-frames, all CPU cores
				return L"-c:v libx264 -preset fast -crf 18 -threads 0 -bf 2 -b_strategy 1";

			case RenderProfile::Balanced:
				// Balanced: medium preset with standard B-frames (original default)
				return L"-c:v libx264 -preset medium -crf 18 -threads 0 -bf 3 -b_strategy 2";

			case RenderProfile::Quality:
				// Maximum quality: slow preset with more B-frames for better compression
				return L"-c:v libx264 -preset slow -crf 15 -threads 0 -bf 4 -b_strategy 2";

			default:
				return L"-c:v libx264 -preset medium -crf 18 -threads 0";
			}
		}
	}

	// Phase 2C: Advanced FFmpeg Settings - Detailed per-profile configuration
	struct FfmpegAdvancedSettings
	{
		int crf = 18;                    // Constant rate factor (H.264 libx264)
		int globalQuality = 20;          // Global quality (H.264/H.265 QSV)
		int preset = 5;                  // Speed/quality tradeoff (0=slow, 10=ultrafast)
		int asyncDepth = 4;              // GPU async depth for pipelining
		bool lookAhead = true;           // Enable look-ahead for B-frame decisions
		int bFrames = 3;                 // B-frame count for reference frames
		int bufferSize = 2000;           // VBV buffer size in kilobits
		bool useAdaptiveBFrames = true;  // Adaptive B-frame insertion
		int refs = 4;                    // Number of reference frames
	};

	// Get advanced FFmpeg settings for the current render profile
	FfmpegAdvancedSettings GetAdvancedFfmpegSettings(RenderProfile profile)
	{
		FfmpegAdvancedSettings settings;

		switch (profile)
		{
		case RenderProfile::UltraSpeed:
			// Prioritize speed over quality
			settings.crf = 20;
			settings.globalQuality = 23;
			settings.preset = 7;
			settings.asyncDepth = 1;
			settings.lookAhead = false;
			settings.bFrames = 0;
			settings.bufferSize = 1000;
			settings.useAdaptiveBFrames = false;
			settings.refs = 1;
			break;

		case RenderProfile::Fast:
			// Good speed with reasonable quality
			settings.crf = 18;
			settings.globalQuality = 20;
			settings.preset = 6;
			settings.asyncDepth = 4;
			settings.lookAhead = false;
			settings.bFrames = 2;
			settings.bufferSize = 2000;
			settings.useAdaptiveBFrames = true;
			settings.refs = 2;
			break;

		case RenderProfile::Balanced:
			// Default balanced settings
			settings.crf = 18;
			settings.globalQuality = 18;
			settings.preset = 5;
			settings.asyncDepth = 4;
			settings.lookAhead = true;
			settings.bFrames = 3;
			settings.bufferSize = 2000;
			settings.useAdaptiveBFrames = true;
			settings.refs = 4;
			break;

		case RenderProfile::Quality:
			// Prioritize quality over speed
			settings.crf = 15;
			settings.globalQuality = 15;
			settings.preset = 1;
			settings.asyncDepth = 8;
			settings.lookAhead = true;
			settings.bFrames = 4;
			settings.bufferSize = 4000;
			settings.useAdaptiveBFrames = true;
			settings.refs = 6;
			break;

		default:
			// Use Balanced as default
			break;
		}

		return settings;
	}

	// Performance optimization helper: Get available CPU core count
	int GetAvailableCpuCores()
	{
		SYSTEM_INFO systemInfo;
		GetSystemInfo(&systemInfo);
		return static_cast<int>(systemInfo.dwNumberOfProcessors);
	}

	// Performance optimization helper: Detect best available GPU encoder
	bool HasQuickSyncGpu()
	{
		// Quick Sync is available on Intel processors with integrated graphics or dedicated Intel Arc GPUs
		// Check for h264_qsv codec availability by attempting to query FFmpeg or checking Windows codec support
		// For now, return true if the system has Intel graphics (can be refined with actual GPU detection)

		// Get processor brand to detect Intel
		int cpuInfo[4] = { 0 };
		char brand[0x40] = { 0 };

		// CPUID call to get CPU brand string
		for (int i = 0; i < 3; i++)
		{
			__cpuid(cpuInfo, 0x80000002 + i);
			memcpy(brand + (i * 16), cpuInfo, sizeof(cpuInfo));
		}

		// Check if brand string contains "Intel"
		return strstr(brand, "Intel") != nullptr;
	}

	// Performance optimization helper: Set process priority for optimal encoding
	void SetEncodingProcessPriority(bool highPriority = true)
	{
		if (highPriority && g_performanceSettings.enableHighPriority)
		{
			// Set current process to HIGH_PRIORITY_CLASS for better encoding performance
			SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
		}
		else
		{
			// Reset to normal priority
			SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
		}
	}

	// Set CPU affinity for current thread to specific cores
	void SetThreadCpuAffinity(DWORD_PTR affinityMask)
	{
		HANDLE hThread = GetCurrentThread();
		if (affinityMask > 0)
		{
			SetThreadAffinityMask(hThread, affinityMask);
		}
	}

	// Set thread priority for encoding threads
	void SetEncodingThreadPriority(int priority = THREAD_PRIORITY_ABOVE_NORMAL)
	{
		HANDLE hThread = GetCurrentThread();
		SetThreadPriority(hThread, priority);
	}

	// Get CPU affinity mask for even distribution across cores
	DWORD_PTR GetCpuAffinityMask(int threadIndex, int totalThreads)
	{
		int cpuCores = GetAvailableCpuCores();
		if (cpuCores <= 0 || totalThreads <= 0)
		{
			return 0;  // Let OS decide
		}

		// Distribute threads evenly across cores
		int coresPerThread = (std::max)(1, cpuCores / totalThreads);
		DWORD_PTR mask = 0;

		for (int i = 0; i < coresPerThread && (threadIndex * coresPerThread + i) < cpuCores; i++)
		{
			mask |= (1ULL << (threadIndex * coresPerThread + i));
		}

		return mask > 0 ? mask : 0;  // Return 0 to let OS decide if no cores available
	}

	// Performance optimization helper: Initialize performance settings based on hardware
	void InitializePerformanceSettings()
	{
		if (g_performanceSettings.autoDetectHardware)
		{
			// Auto-detect CPU cores
			int cpuCores = GetAvailableCpuCores();
			g_performanceSettings.cpuMaxThreads = cpuCores;

			// Auto-detect GPU capabilities
			g_performanceSettings.enableGpuAcceleration = HasQuickSyncGpu();

			// Set default profile based on CPU core count
			// High core count (8+) → UltraSpeed, Medium (4-7) → Fast, Low (1-3) → Balanced
			if (cpuCores >= 8)
			{
				g_performanceSettings.renderProfile = RenderProfile::UltraSpeed;
			}
			else if (cpuCores >= 4)
			{
				g_performanceSettings.renderProfile = RenderProfile::Fast;
			}
			else
			{
				g_performanceSettings.renderProfile = RenderProfile::Balanced;
			}
		}
	}

	// Forward declaration for initialization (implemented later after task structures)
	void InitializeParallelEncodingWorkersImpl();
	void JoinParallelEncodingWorkers();

	// Phase 2A: Parallel Processing Queue Management

	// Add a task to the encoding queue
	void EnqueueEncodingTask(const EncodingTask& task)
	{
		if (!g_parallelProcessingEnabled) return;

		std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
		g_encodingQueue.pendingTasks.push_back(task);
		g_encodingQueue.taskAvailable.notify_all();
	}

	// Wait for the highest priority task of one type. Returns false on shutdown.
	bool GetNextEncodingTask(TaskType type, EncodingTask& outTask)
	{
		std::unique_lock<std::mutex> lock(g_encodingQueue.queueLock);
		auto& pending = g_encodingQueue.pendingTasks;
		while (true)
		{
			size_t best = pending.size();
			for (size_t i = 0; i < pending.size(); ++i)
			{
				if (pending[i].type == type && (best == pending.size() || pending[i].priority > pending[best].priority))
				{
					best = i;
				}
			}
			if (best != pending.size())
			{
				outTask = pending[best];
				pending.erase(pending.begin() + best);
				g_encodingQueue.activeTasks.push_back(outTask);
				return true;
			}
			if (g_encodingQueue.shutdownRequested)
			{
				return false;
			}
			g_encodingQueue.taskAvailable.wait(lock);
		}
	}

	// Remove a finished task from the active list
	void CompleteEncodingTask(const std::wstring& taskId)
	{
		std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);

		for (auto it = g_encodingQueue.activeTasks.begin(); it != g_encodingQueue.activeTasks.end(); ++it)
		{
			if (it->taskId == taskId)
			{
				g_encodingQueue.activeTasks.erase(it);
				break;
			}
		}
	}

	// Get current queue size (for UI display)
	int GetPendingTaskCount()
	{
		std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
		return static_cast<int>(g_encodingQueue.pendingTasks.size());
	}

	// Wait for all pending tasks to complete
	HRESULT WaitForAllTasksCompletion(DWORD timeoutMs = INFINITE)
	{
		ULONGLONG startTime = GetTickCount64();

		while (true)
		{
			{
				std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);

				if (g_encodingQueue.pendingTasks.empty() && g_encodingQueue.activeTasks.empty())
				{
					return S_OK;
				}
			}

				if (timeoutMs != INFINITE)
				{
					ULONGLONG elapsed = GetTickCount64() - startTime;
					if (elapsed > timeoutMs)
					{
						return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
					}
				}

				Sleep(100);  // Check every 100ms
				}
			}

			// Batch processing: Enqueue multiple encoding tasks for concurrent processing
			void EnqueueBatchEncodingTasks(const std::vector<EncodingTask>& tasks)
			{
				if (!g_parallelProcessingEnabled || tasks.empty()) return;

				std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
				for (const auto& task : tasks)
				{
					g_encodingQueue.pendingTasks.push_back(task);
				}
				g_encodingQueue.taskAvailable.notify_all();
			}

			// Get status of all pending and active tasks
			void GetEncodingQueueStatus(int& outPendingCount, int& outActiveCount)
			{
				std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
				outPendingCount = static_cast<int>(g_encodingQueue.pendingTasks.size());
				outActiveCount = static_cast<int>(g_encodingQueue.activeTasks.size());
			}

			// Performance monitoring: Get encoding queue utilization (0-100%)
			int GetEncodingQueueUtilization()
			{
				std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
				int totalTasks = static_cast<int>(g_encodingQueue.pendingTasks.size() + g_encodingQueue.activeTasks.size());
				return (totalTasks > 0) ? 100 : 0;  // Simple: 0% if empty, 100% if any tasks
			}

			// Generate unique task ID for tracking in parallel queue
			std::wstring GenerateTaskId()
			{
				static std::atomic<int> taskCounter = 0;
				std::wstringstream ss;
				ss << L"task_" << GetTickCount64() << L"_" << taskCounter++;
				return ss.str();
			}

			// Update performance metrics when task completes
			void UpdatePerformanceMetrics(TaskType taskType, HRESULT result, ULONGLONG elapsedMs)
			{
				g_performanceMetrics.totalProcessingTimeMs += elapsedMs;
				g_performanceMetrics.tasksCompleted++;

				if (SUCCEEDED(result))
				{
					g_performanceMetrics.tasksSucceeded++;
					if (taskType == TaskType::Video)
						g_performanceMetrics.gpuProcessingTimeMs += elapsedMs;
					else
						g_performanceMetrics.cpuProcessingTimeMs += elapsedMs;
				}
				else
				{
					g_performanceMetrics.tasksFailed++;
				}
			}

			// Get current performance metrics
			PerformanceMetrics GetPerformanceMetrics()
			{
				// Update peak queue depth
				int pending, active;
				GetEncodingQueueStatus(pending, active);
				int currentDepth = pending + active;
				if (currentDepth > g_performanceMetrics.peakQueueDepth)
					g_performanceMetrics.peakQueueDepth = static_cast<double>(currentDepth);

				g_performanceMetrics.parallelProcessingUsed = g_parallelProcessingEnabled && (g_performanceMetrics.tasksCompleted > 0);
				return g_performanceMetrics;
			}

			// Reset performance metrics for new session
			void ResetPerformanceMetrics()
			{
				g_performanceMetrics = PerformanceMetrics();
			}

			// Phase 2A: Worker Threads for Parallel Processing
			// (Implementations deferred to after task structures are defined)

			// Initialize parallel encoding workers
			void InitializeParallelEncodingWorkers()
				{
					// Forward to implementation defined after task structures
					InitializeParallelEncodingWorkersImpl();
				}

				// Shutdown parallel encoding workers gracefully
				void ShutdownParallelEncodingWorkers()
				{
					{
						std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);
						g_encodingQueue.shutdownRequested = true;
					}
					g_encodingQueue.taskAvailable.notify_all();
					g_parallelProcessingEnabled = false;
					JoinParallelEncodingWorkers();
				}

				// UI Helper: Create render profile selection control
				HWND CreateRenderProfileCombo(HWND parentWindow, int controlId, int x, int y, int width, int height)
				{
					HWND comboBox = CreateWindowExW(0, L"COMBOBOX", nullptr,
						CBS_DROPDOWNLIST | WS_CHILD | WS_VISIBLE,
						x, y, width, height,
						parentWindow, reinterpret_cast<HMENU>(static_cast<intptr_t>(controlId)), GetModuleHandleW(nullptr), nullptr);

					if (!comboBox) return nullptr;

					// Add render profile options
					SendMessageW(comboBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ultra Speed (Fastest)"));
					SendMessageW(comboBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Fast (Good Quality)"));
					SendMessageW(comboBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Balanced (Default)"));
					SendMessageW(comboBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Quality (Best)"));

					// Set default selection based on current profile
					int selection = static_cast<int>(g_performanceSettings.renderProfile);
					SendMessageW(comboBox, CB_SETCURSEL, (std::min)(selection, 3), 0);

					return comboBox;
				}

				// Update render profile from UI selection
				void UpdateRenderProfileFromUI(HWND comboBox)
				{
					if (!comboBox) return;

					LRESULT selection = SendMessageW(comboBox, CB_GETCURSEL, 0, 0);
					if (selection >= 0 && selection <= 3)
					{
						g_performanceSettings.renderProfile = static_cast<RenderProfile>(selection);
					}
				}

				void RefreshVoiceModelDropdown()
	{
		if (!g_modelCombo)
		{
			return;
		}
		SendMessageW(g_modelCombo, CB_RESETCONTENT, 0, 0);
		g_availableVoiceModels.clear();
		SendMessageW(g_modelCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Select a Piper voice..."));
		const std::wstring folder = GetDownloadDirectory();
		if (!folder.empty())
		{
			CollectVoiceModels(folder);
		}
		if (!g_voiceModelPath.empty() && GetFileAttributesW(g_voiceModelPath.c_str()) != INVALID_FILE_ATTRIBUTES &&
			GetFileAttributesW((g_voiceModelPath + L".json").c_str()) != INVALID_FILE_ATTRIBUTES &&
			std::none_of(g_availableVoiceModels.begin(), g_availableVoiceModels.end(),
				[](const std::wstring& existing) { return _wcsicmp(existing.c_str(), g_voiceModelPath.c_str()) == 0; }))
		{
			g_availableVoiceModels.push_back(g_voiceModelPath);
		}
		int selected = 0;
		for (size_t i = 0; i < g_availableVoiceModels.size(); ++i)
		{
			const std::wstring& modelPath = g_availableVoiceModels[i];
			const size_t slash = modelPath.find_last_of(L"\\/");
			std::wstring displayName = slash == std::wstring::npos ? modelPath : modelPath.substr(slash + 1);
			if (displayName.size() > 5)
			{
				displayName.resize(displayName.size() - 5);
			}
			SendMessageW(g_modelCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(displayName.c_str()));
			if (_wcsicmp(modelPath.c_str(), g_voiceModelPath.c_str()) == 0)
			{
				selected = static_cast<int>(i + 1);
			}
		}
		SendMessageW(g_modelCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Browse for a voice model..."));
		SendMessageW(g_modelCombo, CB_SETCURSEL, selected, 0);
	}

	void ShowDownloadError(HWND owner, const wchar_t* operation, HRESULT result)
	{
		wchar_t code[32]{};
		swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(result));
		std::wstring message = std::wstring(operation) + L" failed.\n\n" + HResultMessage(result);
		if (result == HRESULT_FROM_WIN32(ERROR_WINHTTP_NAME_NOT_RESOLVED))
		{
			message += L"\n\nWindows could not resolve the Hugging Face download server. Check your internet connection, DNS settings, VPN, or firewall, then try again.";
		}
		message += L"\nError: ";
		message += code;
		MessageBoxW(owner, message.c_str(), L"Download failed", MB_OK | MB_ICONERROR);
	}

	void DownloadPiper(HWND owner)
	{
		const std::wstring folder = GetDownloadDirectory();
		if (folder.empty())
		{
			ShowDownloadError(owner, L"Finding the local app-data folder", HRESULT_FROM_WIN32(GetLastError()));
			return;
		}
		const std::wstring archive = folder + L"\\piper_windows_amd64.zip";
		const HRESULT download = DownloadHttpsFile(owner,
			L"https://github.com/rhasspy/piper/releases/download/2023.11.14-2/piper_windows_amd64.zip",
			archive, L"Piper engine");
		if (FAILED(download))
		{
			ShowDownloadError(owner, L"Downloading Piper from the official release archive", download);
			SetStatus(L"Piper download failed.");
			return;
		}
		const std::wstring installFolder = folder + L"\\piper";
		const HRESULT extraction = ExtractZip(owner, archive, installFolder);
		if (FAILED(extraction))
		{
			ShowDownloadError(owner, L"Extracting Piper", extraction);
			SetStatus(L"Piper extraction failed.");
			return;
		}
		std::wstring executable;
		if (!FindNamedFile(installFolder, L"piper.exe", executable))
		{
			MessageBoxW(owner, L"The downloaded archive did not contain piper.exe.", L"Piper install failed", MB_OK | MB_ICONERROR);
			return;
		}
		g_piperExecutable = executable;
		SaveSettings(owner);
		SetWindowTextW(g_piperButton, L"Piper ready");
		SetStatus(L"Piper installed. Download a voice model to continue.");
		UpdateCharacterCount();
	}

	DWORD WINAPI VoiceDownloadWorker(void* parameter)
	{
		std::unique_ptr<VoiceDownloadTask> task(static_cast<VoiceDownloadTask*>(parameter));
		const std::wstring modelUrl = L"https://huggingface.co/rhasspy/piper-voices/resolve/main/" +
			task->relativePath + L".onnx?download=true";
		const std::wstring configUrl = L"https://huggingface.co/rhasspy/piper-voices/resolve/main/" +
			task->relativePath + L".onnx.json?download=true";
		task->result = DownloadHttpsFile(task->owner, modelUrl.c_str(), task->modelPath, L"high-quality Piper voice model");
		if (SUCCEEDED(task->result))
		{
			task->result = DownloadHttpsFile(task->owner, configUrl.c_str(), task->configPath, L"voice model configuration");
		}
		if (SUCCEEDED(task->result))
		{
			WIN32_FILE_ATTRIBUTE_DATA modelInfo{};
			if (!GetFileAttributesExW(task->modelPath.c_str(), GetFileExInfoStandard, &modelInfo))
			{
				task->result = HRESULT_FROM_WIN32(GetLastError());
			}
			else
			{
				const ULONGLONG modelSize = (static_cast<ULONGLONG>(modelInfo.nFileSizeHigh) << 32) | modelInfo.nFileSizeLow;
				if (modelSize < task->expectedSize * 9 / 10)
				{
					task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				}
			}
		}
		if (FAILED(task->result))
		{
			DeleteFileW(task->modelPath.c_str());
			DeleteFileW(task->configPath.c_str());
		}
		VoiceDownloadTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, VoiceDownloadCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
		{
			delete completedTask;
		}
		return 0;
	}

	void DownloadVoiceModel(HWND owner, const wchar_t* voice, const wchar_t* relativePath, ULONGLONG expectedSize)
	{
		if (g_voiceDownloadRunning)
		{
			return;
		}
		wchar_t sizeText[64]{};
		swprintf_s(sizeText, L"%.0f MB", static_cast<double>(expectedSize) / (1024.0 * 1024.0));
		const std::wstring prompt = L"Download the high-quality " + std::wstring(voice) +
			L" Piper voice? The model is about " + sizeText +
			L". It uses more memory and may synthesize more slowly than a medium-quality model.";
		if (MessageBoxW(owner, prompt.c_str(), L"Download high-quality voice", MB_YESNO | MB_ICONQUESTION) != IDYES)
		{
			return;
		}

		const std::wstring folder = GetDownloadDirectory();
		if (folder.empty())
		{
			ShowDownloadError(owner, L"Finding the local app-data folder", HRESULT_FROM_WIN32(GetLastError()));
			return;
		}
		auto task = std::unique_ptr<VoiceDownloadTask>(new (std::nothrow) VoiceDownloadTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start the voice download.", L"Download failed", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		task->voice = voice;
		task->relativePath = relativePath;
		task->modelPath = folder + L"\\" + voice + L".onnx";
		task->configPath = task->modelPath + L".json";
		task->expectedSize = expectedSize;

		g_voiceDownloadRunning = true;
		SetStatus(L"Starting high-quality voice download...");
		UpdateToolsStatus();
		HANDLE worker = CreateThread(nullptr, 0, VoiceDownloadWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			g_voiceDownloadRunning = false;
			ShowDownloadError(owner, L"Starting the voice download worker", error);
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteVoiceDownload(VoiceDownloadTask* task)
	{
		g_voiceDownloadRunning = false;
		UpdateToolsStatus();
		if (FAILED(task->result))
		{
			SetStatus(L"Voice model download failed.");
			ShowDownloadError(task->owner, L"Downloading the voice model from Hugging Face", task->result);
			delete task;
			return;
		}
		g_voiceModelPath = task->modelPath;
		SaveSettings(task->owner);
		RefreshVoiceModelDropdown();
		UpdateSpeechEngineLabel();
		SetStatus(L"High-quality neural voice downloaded and ready for offline use.");
		UpdateCharacterCount();
		delete task;
	}

	DWORD WINAPI FfmpegSetupWorker(void* parameter)
	{
		auto* task = static_cast<FfmpegSetupTask*>(parameter);
		const std::wstring folder = GetDownloadDirectory();
		if (folder.empty())
		{
			task->failedStep = L"Finding the local app-data folder";
			const DWORD error = GetLastError();
			task->result = HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_PATH_NOT_FOUND : error);
		}
		else
		{
			const std::wstring archive = folder + L"\\ffmpeg-release-essentials.zip";
			task->result = DownloadHttpsFile(task->owner, L"https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip",
				archive, L"FFmpeg essentials");
			if (FAILED(task->result)) task->failedStep = L"Downloading FFmpeg from gyan.dev";
			if (SUCCEEDED(task->result))
			{
				task->result = ExtractZip(task->owner, archive, folder + L"\\ffmpeg");
				if (FAILED(task->result)) task->failedStep = L"Extracting the FFmpeg archive";
			}
			if (SUCCEEDED(task->result) && !FindNamedFile(folder + L"\\ffmpeg", L"ffmpeg.exe", task->executable))
			{
				task->result = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
				task->failedStep = L"Locating ffmpeg.exe in the extracted files";
			}
		}
		if (!PostMessageW(task->owner, FfmpegSetupCompleteMessage, 0, reinterpret_cast<LPARAM>(task)))
			delete task;
		return 0;
	}

	void DownloadFfmpeg(HWND owner)
	{
		if (g_ffmpegSetupRunning) return;
		const int confirm = MessageBoxW(owner,
			L"Download the Windows essentials build from gyan.dev? It includes FFmpeg and may require several hundred megabytes of disk space. This Windows build is provided by a third party.",
			L"Download FFmpeg", MB_YESNO | MB_ICONWARNING);
		if (confirm != IDYES) return;
		auto task = std::unique_ptr<FfmpegSetupTask>(new (std::nothrow) FfmpegSetupTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start FFmpeg setup.", L"Setup failed", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		g_ffmpegSetupRunning = true;
		SetWindowTextW(g_ffmpegButton, L"Installing...");
		SetStatus(L"Downloading FFmpeg in the background. You can continue working.");
		UpdateToolsStatus();
		HANDLE worker = CreateThread(nullptr, 0, FfmpegSetupWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			g_ffmpegSetupRunning = false;
			SetWindowTextW(g_ffmpegButton, L"Set FFmpeg...");
			UpdateToolsStatus();
			ShowDownloadError(owner, L"Starting the FFmpeg setup worker", error);
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteFfmpegSetup(FfmpegSetupTask* task)
	{
		g_ffmpegSetupRunning = false;
		if (FAILED(task->result))
		{
			SetWindowTextW(g_ffmpegButton, g_ffmpegExecutable.empty() ? L"Set FFmpeg..." : L"FFmpeg ready");
			SetStatus(L"FFmpeg setup failed.");
			ShowDownloadError(task->owner, task->failedStep.c_str(), task->result);
			delete task;
			UpdateToolsStatus();
			return;
		}
		g_ffmpegExecutable = task->executable;
		SaveSettings(task->owner);
		SetWindowTextW(g_ffmpegButton, L"FFmpeg ready");
		SetStatus(L"FFmpeg installed and ready.");
		UpdateVideoButtons();
		UpdateToolsStatus();
		delete task;
	}

	bool FileMeetsMinimumSize(const std::wstring& path, ULONGLONG minimumSize)
	{
		WIN32_FILE_ATTRIBUTE_DATA info{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
		{
			return false;
		}
		const ULONGLONG size = (static_cast<ULONGLONG>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
		return size >= minimumSize;
	}

	bool Is64BitExecutable(const std::wstring& path)
	{
		DWORD binaryType = 0;
		return GetBinaryTypeW(path.c_str(), &binaryType) && binaryType == SCS_64BIT_BINARY;
	}

	bool WriteEmbeddedKinyarwandaWorker(const std::wstring& destination)
	{
		const HRSRC resource = FindResourceW(g_instance, MAKEINTRESOURCEW(IDR_KINYARWANDA_WORKER), RT_RCDATA);
		if (!resource) return false;
		const DWORD size = SizeofResource(g_instance, resource);
		const HGLOBAL loaded = LoadResource(g_instance, resource);
		const void* data = loaded ? LockResource(loaded) : nullptr;
		if (!data || size == 0) return false;
		HANDLE file = CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		DWORD written = 0;
		const BOOL succeeded = WriteFile(file, data, size, &written, nullptr);
		CloseHandle(file);
		return succeeded && written == size;
	}

	bool WriteEmbeddedKokoroWorker(const std::wstring& destination)
	{
		const HRSRC resource = FindResourceW(g_instance, MAKEINTRESOURCEW(IDR_KOKORO_WORKER), RT_RCDATA);
		if (!resource)
		{
			return false;
		}
		const DWORD size = SizeofResource(g_instance, resource);
		const HGLOBAL loaded = LoadResource(g_instance, resource);
		const void* data = loaded ? LockResource(loaded) : nullptr;
		if (!data || size == 0)
		{
			return false;
		}
		HANDLE file = CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			return false;
		}
		DWORD written = 0;
		const BOOL succeeded = WriteFile(file, data, size, &written, nullptr);
		CloseHandle(file);
		return succeeded && written == size;
	}

	std::wstring ReadUtf8File(const std::wstring& path)
	{
		std::ifstream input(path, std::ios::binary);
		if (!input)
		{
			return {};
		}
		std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		if (bytes.empty())
		{
			return {};
		}
		const bool hasUtf16LeBom = bytes.size() >= 2 &&
			static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE;
		bool looksLikeUtf16Le = hasUtf16LeBom;
		if (!looksLikeUtf16Le && bytes.size() >= 4 && bytes.size() % 2 == 0)
		{
			size_t oddNulls = 0;
			size_t evenNulls = 0;
			for (size_t i = 0; i < bytes.size(); ++i)
			{
				if (bytes[i] == '\0')
				{
					(i % 2 == 0 ? evenNulls : oddNulls)++;
				}
			}
			looksLikeUtf16Le = oddNulls > bytes.size() / 8 && oddNulls > evenNulls * 2;
		}
		if (looksLikeUtf16Le)
		{
			const size_t offset = hasUtf16LeBom ? 2 : 0;
			const size_t wideCount = (bytes.size() - offset) / sizeof(wchar_t);
			std::wstring result(wideCount, L'\0');
			memcpy(result.data(), bytes.data() + offset, wideCount * sizeof(wchar_t));
			while (!result.empty() && result.back() == L'\0')
			{
				result.pop_back();
			}
			return result;
		}
		const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
		if (length <= 0)
		{
			return {};
		}
		std::wstring result(static_cast<size_t>(length), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), result.data(), length);
		return result;
	}

	HRESULT RunKokoroSetupCommand(HWND owner, const std::wstring& script, const std::wstring& logPath,
		const wchar_t* status, std::wstring& errorDetail)
	{
		const std::wstring redirected = L"& { " + script + L" } *> " + PowerShellQuote(logPath) +
			L"; $scriptSucceeded = $?; if (-not $scriptSucceeded) { exit 1 }; "
			L"if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }";
		const HRESULT result = RunPowerShellScript(owner, redirected, status);
		if (FAILED(result))
		{
			errorDetail = ReadUtf8File(logPath);
			if (errorDetail.size() > 8192)
			{
				errorDetail = errorDetail.substr(errorDetail.size() - 8192);
			}
			if (errorDetail.empty())
			{
				errorDetail = L"The PowerShell download command failed without producing diagnostic output.";
			}
		}
		return result;
	}

	HRESULT RunKokoroPython(HWND owner, const std::wstring& python, const std::wstring& arguments,
		const std::wstring& workingDirectory, const std::wstring& logPath,
		const wchar_t* status, std::wstring& errorDetail)
	{
		DeleteFileW(logPath.c_str());
		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE log = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		HANDLE nullInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
			&security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (log == INVALID_HANDLE_VALUE || nullInput == INVALID_HANDLE_VALUE)
		{
			const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
			if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
			if (nullInput != INVALID_HANDLE_VALUE) CloseHandle(nullInput);
			return result;
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = nullInput;
		startup.hStdOutput = log;
		startup.hStdError = log;
		PROCESS_INFORMATION process{};
		const std::wstring command = QuoteWindowsArgument(python) + L" " + arguments;
		std::vector<wchar_t> mutableCommand(command.begin(), command.end());
		mutableCommand.push_back(L'\0');
		PostMessageW(owner, AudioStatusMessage, 0, reinterpret_cast<LPARAM>(status));
		const BOOL created = StartProcess(python.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS,
			workingDirectory.c_str(), &startup, &process);
		const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
		CloseHandle(log);
		CloseHandle(nullInput);
		if (!created)
		{
			const HRESULT result = HRESULT_FROM_WIN32(createError);
			errorDetail = L"Could not start the app-local Python process: " + HResultMessage(result);
			return result;
		}
		const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
		DWORD exitCode = 0;
		HRESULT result = waitResult == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exitCode)
			? (exitCode == 0 ? S_OK : E_FAIL)
			: HRESULT_FROM_WIN32(GetLastError());
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		errorDetail = ReadUtf8File(logPath);
		if (errorDetail.size() > 8192)
		{
			errorDetail = errorDetail.substr(errorDetail.size() - 8192);
		}
		return result;
	}

	bool KokoroRuntimeReady(bool useOpenVino, int openVinoModel)
	{
		const std::wstring folder = GetKokoroDirectory();
		const std::wstring runtimeName = useOpenVino ? L"python-openvino" : L"python";
		const std::wstring markerName = useOpenVino
			? (openVinoModel == 2 ? L"kokoro-openvino-fp16-ready.txt" : L"kokoro-openvino-int8-ready.txt")
			: L"kokoro-ready.txt";
		const std::wstring modelDirectory = useOpenVino ? GetKokoroOpenVinoModelDirectory(folder, openVinoModel) : L"";
		return !folder.empty() &&
			GetFileAttributesW((folder + L"\\" + runtimeName + L"\\python.exe").c_str()) != INVALID_FILE_ATTRIBUTES &&
			(useOpenVino
				? (FileMeetsMinimumSize(modelDirectory + L"\\openvino_model.xml", 1000000) &&
					FileMeetsMinimumSize(modelDirectory + L"\\openvino_model.bin", openVinoModel == 2 ? 180000000ULL : 110000000ULL) &&
					FileMeetsMinimumSize(modelDirectory + L"\\config.json", 1000))
				: (FileMeetsMinimumSize(folder + L"\\kokoro-v1.0.fp16.onnx", 163527961ULL) &&
					FileMeetsMinimumSize(folder + L"\\voices-v1.0.bin", 28214398ULL))) &&
			GetFileAttributesW((folder + L"\\KokoroWorker.py").c_str()) != INVALID_FILE_ATTRIBUTES &&
			GetFileAttributesW((folder + L"\\" + markerName).c_str()) != INVALID_FILE_ATTRIBUTES;
	}

	bool KinyarwandaRuntimeReady()
	{
		const std::wstring folder = GetKinyarwandaDirectory();
		return !folder.empty() &&
			FileMeetsMinimumSize(folder + L"\\model\\model.safetensors", 145000000ULL) &&
			FileMeetsMinimumSize(folder + L"\\model\\config.json", 1000) &&
			FileMeetsMinimumSize(folder + L"\\model\\vocab.json", 100) &&
			GetFileAttributesW((folder + L"\\python\\python.exe").c_str()) != INVALID_FILE_ATTRIBUTES &&
			GetFileAttributesW((folder + L"\\KinyarwandaWorker.py").c_str()) != INVALID_FILE_ATTRIBUTES &&
			GetFileAttributesW((folder + L"\\kinyarwanda-ready.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
	}

	bool WhisperRuntimeReady()
	{
		const std::wstring folder = GetWhisperDirectory();
		std::wstring executable;
		return !folder.empty() && FindNamedFile(folder, L"whisper-cli.exe", executable) &&
			FileMeetsMinimumSize(folder + L"\\ggml-small.en.bin", 450ULL * 1024 * 1024);
	}

	DWORD WINAPI WhisperSetupWorker(void* parameter)
	{
		std::unique_ptr<WhisperSetupTask> task(static_cast<WhisperSetupTask*>(parameter));
		const std::wstring folder = GetWhisperDirectory();
		if (folder.empty())
		{
			task->failedStep = L"Creating the app-local Whisper folder";
			task->result = HRESULT_FROM_WIN32(GetLastError());
		}
		else
		{
			task->result = S_OK;
		}
		const std::wstring archive = folder + L"\\whisper-blas.zip";
#ifdef _WIN64
		constexpr ULONGLONG minimumArchiveSize = 20ULL * 1024 * 1024;
#else
		constexpr ULONGLONG minimumArchiveSize = 10ULL * 1024 * 1024;
#endif
		if (SUCCEEDED(task->result) && !WhisperRuntimeReady())
		{
			if (!FileMeetsMinimumSize(archive, minimumArchiveSize))
			{
				task->failedStep = L"Downloading the official Whisper CPU runtime";
#ifdef _WIN64
				task->result = DownloadHttpsFile(task->owner,
					L"https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-blas-bin-x64.zip",
					archive, L"Whisper CPU runtime");
#else
				task->result = DownloadHttpsFile(task->owner,
					L"https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-blas-bin-Win32.zip",
					archive, L"Whisper CPU runtime");
#endif
			}
			if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(archive, minimumArchiveSize))
			{
				task->failedStep = L"Validating the downloaded Whisper runtime";
				task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = L"Extracting the Whisper runtime";
				task->result = ExtractZip(task->owner, archive, folder);
			}
			std::wstring executable;
			if (SUCCEEDED(task->result) && !FindNamedFile(folder, L"whisper-cli.exe", executable))
			{
				task->failedStep = L"Locating whisper-cli.exe in the downloaded runtime";
				task->result = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
			}
		}
		const std::wstring modelPath = folder + L"\\ggml-small.en.bin";
		if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(modelPath, 450ULL * 1024 * 1024))
		{
			task->failedStep = L"Downloading the Whisper small English model";
			task->result = DownloadHttpsFile(task->owner,
				L"https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.en.bin?download=true",
				modelPath, L"Whisper speech-alignment model (about 466 MB)");
			if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(modelPath, 450ULL * 1024 * 1024))
			{
				task->failedStep = L"Validating the downloaded Whisper model";
				task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			}
		}
		WhisperSetupTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, WhisperSetupCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
		{
			delete completedTask;
		}
		return 0;
	}

	void InstallWhisper(HWND owner)
	{
		if (g_whisperSetupRunning)
		{
			return;
		}
		if (WhisperRuntimeReady())
		{
			SetStatus(L"Whisper speech-alignment runtime and model are ready.");
			return;
		}
		if (MessageBoxW(owner,
			L"Install the offline Whisper CPU alignment runtime and its English speech model? This downloads about 490 MB and keeps it in Audio Make's app-local data folder. Caption recognition adds processing time during video export.",
			L"Install speech-aligned captions", MB_YESNO | MB_ICONQUESTION) != IDYES)
		{
			return;
		}
		auto task = std::unique_ptr<WhisperSetupTask>(new (std::nothrow) WhisperSetupTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start Whisper setup.", L"Whisper setup failed", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		g_whisperSetupRunning = true;
		SetStatus(L"Installing Whisper speech-alignment runtime and model...");
		UpdateToolsStatus();
		HANDLE worker = CreateThread(nullptr, 0, WhisperSetupWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			g_whisperSetupRunning = false;
			UpdateToolsStatus();
			ShowDownloadError(owner, L"Starting the Whisper setup worker", HRESULT_FROM_WIN32(GetLastError()));
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteWhisperSetup(WhisperSetupTask* task)
	{
		std::unique_ptr<WhisperSetupTask> completedTask(task);
		g_whisperSetupRunning = false;
		UpdateToolsStatus();
		if (FAILED(task->result) || !WhisperRuntimeReady())
		{
			const HRESULT result = FAILED(task->result) ? task->result : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			std::wstring message = L"Whisper setup failed while " + task->failedStep + L".\n\n" + HResultMessage(result);
			if (result == HRESULT_FROM_WIN32(ERROR_WINHTTP_NAME_NOT_RESOLVED))
			{
				message += L"\n\nWindows could not resolve a download host. Check your internet connection, DNS settings, VPN, or firewall, then retry from Help.";
			}
			MessageBoxW(task->owner, message.c_str(), L"Whisper setup failed", MB_OK | MB_ICONERROR);
			SetStatus(L"Whisper setup failed.");
			UpdateToolsStatus();
			return;
		}
		SetStatus(L"Whisper is ready. Video exports will time captions from the generated speech.");
		UpdateToolsStatus();
	}

	DWORD WINAPI KokoroSetupWorker(void* parameter)
	{
		std::unique_ptr<KokoroSetupTask> task(static_cast<KokoroSetupTask*>(parameter));
		const bool useOpenVino = task->useOpenVino;
		const int openVinoModel = task->openVinoModel;
		const std::wstring folder = GetKokoroDirectory();
		if (!folder.empty())
		{
			const std::wstring marker = folder + (useOpenVino
				? (openVinoModel == 2 ? L"\\kokoro-openvino-fp16-ready.txt" : L"\\kokoro-openvino-int8-ready.txt")
				: L"\\kokoro-ready.txt");
			DeleteFileW(marker.c_str());
		}
		const std::wstring pythonFolder = folder + (useOpenVino ? L"\\python-openvino" : L"\\python");
		const std::wstring python = pythonFolder + L"\\python.exe";
		const std::wstring logPath = folder + (useOpenVino ? L"\\kokoro-openvino-setup.log" : L"\\kokoro-setup.log");
		try
		{
			if (folder.empty())
			{
				task->failedStep = L"Creating the app-local Kokoro folder";
				task->result = HRESULT_FROM_WIN32(GetLastError());
			}
			else
			{
				task->result = S_OK;
				SYSTEM_INFO nativeSystemInfo{};
				GetNativeSystemInfo(&nativeSystemInfo);
				const bool supportedArchitecture = useOpenVino
					? nativeSystemInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64
					: (nativeSystemInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ||
						nativeSystemInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64);
				if (!supportedArchitecture)
				{
					task->failedStep = L"Checking whether this Windows installation supports the 64-bit Kokoro runtime";
					task->result = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
				}
			}
			const std::wstring pythonArchive = folder + L"\\python-3.12.10-embed-amd64.zip";
			const std::wstring pythonConfig = pythonFolder + L"\\python312._pth";
			if (SUCCEEDED(task->result) &&
				(GetFileAttributesW(pythonConfig.c_str()) == INVALID_FILE_ATTRIBUTES || !Is64BitExecutable(python)))
			{
				if (!FileMeetsMinimumSize(pythonArchive, 8ULL * 1024 * 1024))
				{
					task->failedStep = L"Downloading the private Python runtime";
					task->result = DownloadHttpsFile(task->owner,
						L"https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip",
						pythonArchive, L"Kokoro Python runtime");
				}
				if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(pythonArchive, 8ULL * 1024 * 1024))
				{
					task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				}
				if (SUCCEEDED(task->result))
				{
					task->failedStep = L"Extracting the private Python runtime";
					task->result = ExtractZip(task->owner, pythonArchive, pythonFolder);
				}
			}
			if (SUCCEEDED(task->result) && !Is64BitExecutable(python))
			{
				task->failedStep = L"Validating the extracted 64-bit Python executable";
				task->result = HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
			}
			const std::wstring modelPath = folder + L"\\kokoro-v1.0.fp16.onnx";
			const std::wstring voicesPath = folder + L"\\voices-v1.0.bin";
			if (!useOpenVino)
			{
				if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(modelPath, 163527961ULL))
				{
					task->failedStep = L"Downloading the Kokoro fp16 voice model";
					task->result = DownloadHttpsFile(task->owner,
						L"https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.1/kokoro-v1.0.fp16.onnx",
						modelPath, L"Kokoro fp16 model (156 MB)");
					if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(modelPath, 163527961ULL))
					{
						task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
					}
				}
				if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(voicesPath, 28214398ULL))
				{
					task->failedStep = L"Downloading Kokoro voice data";
					task->result = DownloadHttpsFile(task->owner,
						L"https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.1/voices-v1.0.bin",
						voicesPath, L"Kokoro voice data (27 MB)");
					if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(voicesPath, 28214398ULL))
					{
						task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
					}
				}
			}
			const std::wstring openVinoModelDirectory = GetKokoroOpenVinoModelDirectory(folder, openVinoModel);
			if (SUCCEEDED(task->result) && useOpenVino &&
				!CreateDirectoryW(openVinoModelDirectory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
			{
				task->failedStep = L"Creating the OpenVINO model directory";
				task->result = HRESULT_FROM_WIN32(GetLastError());
			}
			if (SUCCEEDED(task->result) && useOpenVino)
			{
				struct OpenVinoAsset
				{
					const wchar_t* relativePath;
					ULONGLONG minimumSize;
					const wchar_t* description;
				};
				const OpenVinoAsset assets[] =
				{
					{ L"config.json", 1000, L"OpenVINO Kokoro model configuration" },
					{ L"openvino_config.json", 100ULL, L"OpenVINO Kokoro runtime configuration" },
					{ L"openvino_model.xml", 1000000, L"OpenVINO Kokoro model graph" },
					{ L"openvino_model.bin", openVinoModel == 2 ? 180000000ULL : 110000000ULL,
						openVinoModel == 2 ? L"Kokoro FP16 weights (~190 MB)" : L"Kokoro INT8 weights (~114 MB)" },
					{ L"voices/af_sarah.bin", 500000, L"Kokoro Sarah voice" },
					{ L"voices/af_bella.bin", 500000, L"Kokoro Bella voice" },
					{ L"voices/af_nicole.bin", 500000, L"Kokoro Nicole voice" },
					{ L"voices/am_michael.bin", 500000, L"Kokoro Michael voice" }
				};
				const std::wstring repository = openVinoModel == 2
					? L"OpenVINO/Kokoro-82M-fp16-ov" : L"OpenVINO/Kokoro-82M-int8-ov";
				for (const OpenVinoAsset& asset : assets)
				{
					if (FAILED(task->result)) break;
					const std::wstring relativePath = asset.relativePath;
					if (openVinoModel == 2 && relativePath == L"openvino_config.json") continue;
					const std::wstring destination = openVinoModelDirectory + L"\\" + relativePath;
					if (FileMeetsMinimumSize(destination, asset.minimumSize)) continue;
					const size_t slash = destination.find_last_of(L"\\/");
					if (slash != std::wstring::npos)
					{
						const std::wstring parent = destination.substr(0, slash);
						if (!CreateDirectoryW(parent.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
						{
							task->failedStep = L"Creating a folder for the OpenVINO model files";
							task->result = HRESULT_FROM_WIN32(GetLastError());
							break;
						}
					}
					task->failedStep = L"Downloading the OpenVINO " + std::wstring(openVinoModel == 2 ? L"FP16" : L"INT8") + L" model";
					const std::wstring url = L"https://huggingface.co/" + repository + L"/resolve/main/" + relativePath + L"?download=true";
					task->result = DownloadHttpsFile(task->owner, url.c_str(), destination, asset.description);
					if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(destination, asset.minimumSize))
					{
						task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
						task->errorDetail = L"A downloaded OpenVINO model file is missing or smaller than expected: " + relativePath;
					}
				}
			}
			if (SUCCEEDED(task->result) && !WriteEmbeddedKokoroWorker(folder + L"\\KokoroWorker.py"))
			{
				task->failedStep = L"Preparing the Kokoro worker";
				task->result = HRESULT_FROM_WIN32(GetLastError());
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = L"Preparing the app-local Python package directory";
				const std::wstring pythonConfig = pythonFolder + L"\\python312._pth";
				const std::wstring configureScript = L"$p=" + PowerShellQuote(pythonConfig) +
					L"; $lines=[System.Collections.Generic.List[string]]::new([string[]][IO.File]::ReadAllLines($p)); "
					L"for($i=0;$i -lt $lines.Count;$i++){if($lines[$i] -match '^#\\s*import site$'){$lines[$i]='import site'}}; "
					L"if(!$lines.Contains('Lib\\site-packages')){$lines.Add('Lib\\site-packages')}; "
					L"[IO.Directory]::CreateDirectory(" + PowerShellQuote(pythonFolder + L"\\Lib\\site-packages") + L") | Out-Null; "
					L"[IO.File]::WriteAllLines($p,$lines,[Text.Encoding]::ASCII)";
				task->result = RunPowerShellScript(task->owner, configureScript, L"Preparing Kokoro's app-local Python environment...");
			}
			const std::wstring getPipPath = folder + L"\\get-pip.py";
			if (SUCCEEDED(task->result))
			{
				task->failedStep = L"Checking the app-local package manager";
				task->result = RunKokoroPython(task->owner, python, L"-m pip --version", folder, logPath,
					L"Checking Kokoro's app-local Python package manager...", task->errorDetail);
				if (FAILED(task->result))
				{
					task->failedStep = L"Downloading Python's package installer";
					task->errorDetail.clear();
					task->result = S_OK;
					if (!FileMeetsMinimumSize(getPipPath, 1024ULL * 1024))
					{
						task->result = DownloadHttpsFile(task->owner, L"https://bootstrap.pypa.io/get-pip.py",
							getPipPath, L"Kokoro package installer");
						if (FAILED(task->result))
						{
							const HRESULT winHttpResult = task->result;
							const std::wstring downloadScript = L"$ErrorActionPreference='Stop'; "
								L"[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; "
								L"Invoke-WebRequest -UseBasicParsing -Uri 'https://bootstrap.pypa.io/get-pip.py' -OutFile " +
								PowerShellQuote(getPipPath) + L"; ";
							task->errorDetail.clear();
							task->result = RunKokoroSetupCommand(task->owner, downloadScript, logPath,
								L"Retrying the Python package installer download...", task->errorDetail);
							if (FAILED(task->result))
							{
								wchar_t winHttpCode[16]{};
								swprintf_s(winHttpCode, L"0x%08lX", static_cast<unsigned long>(winHttpResult));
								task->errorDetail += L"\n\nThe WinHTTP download attempt also failed with ";
								task->errorDetail += winHttpCode;
							}
						}
					}
					if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(getPipPath, 1024ULL * 1024))
					{
						task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
						task->errorDetail = L"The downloaded get-pip.py file is missing or smaller than expected.";
					}
					if (SUCCEEDED(task->result))
					{
						task->failedStep = L"Installing or repairing the app-local package manager";
						const std::wstring arguments = QuoteWindowsArgument(getPipPath) + L" --disable-pip-version-check";
						task->result = RunKokoroPython(task->owner, python, arguments, folder, logPath,
							L"Installing Kokoro's private Python package manager...", task->errorDetail);
					}
				}
			}
			if (SUCCEEDED(task->result) && useOpenVino)
			{
				task->failedStep = L"Installing the CPU PyTorch runtime required by OpenVINO Kokoro";
				const std::wstring torchInstall = L"-m pip install --disable-pip-version-check --no-warn-script-location "
					L"--index-url https://download.pytorch.org/whl/cpu torch";
				task->result = RunKokoroPython(task->owner, python, torchInstall, folder, logPath,
					L"Installing the CPU support library for OpenVINO Kokoro...", task->errorDetail);
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = useOpenVino
					? L"Installing OpenVINO, Optimum Intel, and Kokoro dependencies"
					: L"Installing ONNX Runtime DirectML and Kokoro dependencies";
				const std::wstring dependencies = useOpenVino
					? L"-m pip install --upgrade --disable-pip-version-check --no-warn-script-location "
						+ QuoteWindowsArgument(openVinoModel == 2 ? L"openvino>=2026.4.0" : L"openvino>=2026.3.0") + L" " +
						QuoteWindowsArgument(L"optimum-intel @ https://github.com/huggingface/optimum-intel/archive/refs/heads/main.zip") + L" " +
						QuoteWindowsArgument(L"kokoro>=0.9.4") + L" " +
						QuoteWindowsArgument(L"misaki[en]") + L" " + QuoteWindowsArgument(L"soundfile")
					: L"-m pip install --disable-pip-version-check --no-warn-script-location " +
						QuoteWindowsArgument(L"onnxruntime-directml==1.20.1") + L" " +
						QuoteWindowsArgument(L"onnx==1.17.0") + L" " +
						QuoteWindowsArgument(L"numpy>=2.0.2") + L" " +
						QuoteWindowsArgument(L"espeakng-loader>=0.2.4") + L" " +
						QuoteWindowsArgument(L"phonemizer>=3.4.0");
				task->result = RunKokoroPython(task->owner, python, dependencies, folder, logPath,
					useOpenVino
						? L"Installing the official OpenVINO Kokoro inference runtime (this may take several minutes)..."
						: L"Installing Kokoro and DirectML GPU support (this may take several minutes)...", task->errorDetail);
				if (SUCCEEDED(task->result) && !useOpenVino)
				{
					task->failedStep = L"Installing the Kokoro package";
					const std::wstring kokoroPackage = L"-m pip install --disable-pip-version-check --no-warn-script-location "
						L"--no-deps " + QuoteWindowsArgument(L"kokoro-onnx==0.6.1");
					task->result = RunKokoroPython(task->owner, python, kokoroPackage, folder, logPath,
						L"Installing the Kokoro speech package...", task->errorDetail);
				}
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = useOpenVino
					? L"Checking the official OpenVINO Kokoro model on the Intel GPU"
					: L"Checking the installed DirectML provider";
				const std::wstring verificationCode = useOpenVino
					? L"import sys; import openvino as ov; from optimum.intel.openvino import OVModelForTextToSpeechSeq2Seq; devices=ov.Core().available_devices; assert 'GPU' in devices, 'No Intel GPU found by OpenVINO: '+str(devices); model=OVModelForTextToSpeechSeq2Seq.from_pretrained(sys.argv[1], device='GPU'); inputs=model.preprocess_input('OpenVINO Kokoro test.', voice='af_sarah', lang_code='a'); audio=model.generate(**inputs); assert audio is not None and audio.numel()>0"
					: L"import onnxruntime as o; import kokoro_onnx; assert 'DmlExecutionProvider' in o.get_available_providers(), o.get_available_providers()";
				const std::wstring verification = L"-c " + QuoteWindowsArgument(verificationCode) +
					(useOpenVino ? L" " + QuoteWindowsArgument(openVinoModelDirectory) : L"");
				task->result = RunKokoroPython(task->owner, python, verification, folder, logPath,
					useOpenVino ? L"Compiling the selected Kokoro IR model for Intel GPU..." : L"Verifying Kokoro and DirectML GPU runtime...",
					task->errorDetail);
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = L"Saving the Kokoro installation status";
				const std::wstring markerPath = folder + (useOpenVino
					? (openVinoModel == 2 ? L"\\kokoro-openvino-fp16-ready.txt" : L"\\kokoro-openvino-int8-ready.txt")
					: L"\\kokoro-ready.txt");
				HANDLE marker = CreateFileW(markerPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
					FILE_ATTRIBUTE_NORMAL, nullptr);
				if (marker == INVALID_HANDLE_VALUE)
				{
					task->result = HRESULT_FROM_WIN32(GetLastError());
				}
				else
				{
					const char ready[] = "ready";
					DWORD written = 0;
					if (!WriteFile(marker, ready, sizeof(ready) - 1, &written, nullptr))
					{
						task->result = HRESULT_FROM_WIN32(GetLastError());
					}
					else if (written != sizeof(ready) - 1)
					{
						task->result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
					}
					CloseHandle(marker);
				}
			}
		}
		catch (const std::exception& error)
		{
			task->failedStep = L"Installing the Kokoro app-local runtime";
			const int length = MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, nullptr, 0);
			if (length > 1)
			{
				task->errorDetail.resize(static_cast<size_t>(length));
				MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, task->errorDetail.data(), length);
				task->errorDetail.pop_back();
			}
			task->result = E_FAIL;
		}
		KokoroSetupTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, KokoroSetupCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
		{
			delete completedTask;
		}
		return 0;
	}

	DWORD WINAPI KinyarwandaSetupWorker(void* parameter)
	{
		std::unique_ptr<KinyarwandaSetupTask> task(static_cast<KinyarwandaSetupTask*>(parameter));
		const std::wstring folder = GetKinyarwandaDirectory();
		const std::wstring pythonFolder = folder + L"\\python";
		const std::wstring python = pythonFolder + L"\\python.exe";
		const std::wstring logPath = folder + L"\\setup.log";
		const std::wstring markerPath = folder + L"\\kinyarwanda-ready.txt";
		DeleteFileW(markerPath.c_str());
		if (folder.empty())
		{
			task->failedStep = L"Preparing the local Kinyarwanda installation folder";
			task->result = HRESULT_FROM_WIN32(GetLastError());
		}
		else task->result = S_OK;
		const std::wstring archive = folder + L"\\python-3.12.10-embed-amd64.zip";
		if (SUCCEEDED(task->result) && GetFileAttributesW((pythonFolder + L"\\python312._pth").c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			if (!FileMeetsMinimumSize(archive, 8ULL * 1024 * 1024))
			{
				task->failedStep = L"Downloading the private Python runtime";
				task->result = DownloadHttpsFile(task->owner, L"https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip", archive, L"Kinyarwanda Python runtime");
			}
			if (SUCCEEDED(task->result))
			{
				task->failedStep = L"Extracting the private Python runtime";
				task->result = ExtractZip(task->owner, archive, pythonFolder);
			}
		}
		if (SUCCEEDED(task->result) && !Is64BitExecutable(python))
		{
			task->failedStep = L"Validating the private 64-bit Python runtime";
			task->result = HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
		}
		if (SUCCEEDED(task->result))
		{
			const std::wstring config = pythonFolder + L"\\python312._pth";
			const std::wstring script = L"$p=" + PowerShellQuote(config) + L"; $l=[System.Collections.Generic.List[string]]::new([string[]][IO.File]::ReadAllLines($p)); "
				L"for($i=0;$i -lt $l.Count;$i++){if($l[$i] -match '^#\\s*import site$'){$l[$i]='import site'}}; if(!$l.Contains('Lib\\site-packages')){$l.Add('Lib\\site-packages')}; "
				L"[IO.Directory]::CreateDirectory(" + PowerShellQuote(pythonFolder + L"\\Lib\\site-packages") + L") | Out-Null; [IO.File]::WriteAllLines($p,$l,[Text.Encoding]::ASCII)";
			task->failedStep = L"Preparing the private Python package directory";
			task->result = RunPowerShellScript(task->owner, script, L"Preparing the Kinyarwanda runtime...");
		}
		const std::wstring getPip = folder + L"\\get-pip.py";
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Checking the private package manager";
			task->result = RunKokoroPython(task->owner, python, L"-m pip --version", folder, logPath, L"Checking Python package manager...", task->errorDetail);
			if (FAILED(task->result))
			{
				task->errorDetail.clear();
				task->result = DownloadHttpsFile(task->owner, L"https://bootstrap.pypa.io/get-pip.py", getPip, L"Python package installer");
				if (SUCCEEDED(task->result)) task->result = RunKokoroPython(task->owner, python, QuoteWindowsArgument(getPip) + L" --disable-pip-version-check", folder, logPath, L"Installing Python package manager...", task->errorDetail);
			}
		}
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Installing the VITS-compatible CPU-only PyTorch runtime";
			task->result = RunKokoroPython(task->owner, python, L"-m pip install --disable-pip-version-check --no-warn-script-location --index-url https://download.pytorch.org/whl/cpu torch==2.6.0", folder, logPath, L"Installing compatible CPU speech libraries (this may take several minutes)...", task->errorDetail);
		}
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Installing the VITS-compatible Hugging Face Transformers version";
			task->result = RunKokoroPython(task->owner, python, L"-m pip install --disable-pip-version-check --no-warn-script-location transformers==4.46.3 safetensors", folder, logPath, L"Installing compatible Kinyarwanda model support...", task->errorDetail);
		}
		const std::wstring modelFolder = folder + L"\\model";
		if (SUCCEEDED(task->result) && !CreateDirectoryW(modelFolder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
		{
			task->failedStep = L"Creating the Kinyarwanda model folder";
			task->result = HRESULT_FROM_WIN32(GetLastError());
		}
		struct Asset { const wchar_t* name; ULONGLONG size; };
		const Asset assets[] = { { L"config.json", 1000 }, { L"model.safetensors", 145000000ULL }, { L"special_tokens_map.json", 20 }, { L"tokenizer_config.json", 100 }, { L"vocab.json", 100 }, { L"README.md", 1000 } };
		for (const Asset& asset : assets)
		{
			if (FAILED(task->result)) break;
			const std::wstring destination = modelFolder + L"\\" + asset.name;
			if (FileMeetsMinimumSize(destination, asset.size)) continue;
			task->failedStep = L"Downloading the Kinyarwanda MMS model and tokenizer";
			const std::wstring url = L"https://huggingface.co/facebook/mms-tts-kin/resolve/main/" + std::wstring(asset.name) + L"?download=true";
			task->result = DownloadHttpsFile(task->owner, url.c_str(), destination, asset.name);
			if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(destination, asset.size)) task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		if (SUCCEEDED(task->result) && !WriteEmbeddedKinyarwandaWorker(folder + L"\\KinyarwandaWorker.py"))
		{
			task->failedStep = L"Preparing the Kinyarwanda speech worker";
			task->result = HRESULT_FROM_WIN32(GetLastError());
		}
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Testing Kinyarwanda speech generation";
			const std::wstring code = L"import sys, torch; from transformers import AutoTokenizer, VitsModel; p=sys.argv[1]; t=AutoTokenizer.from_pretrained(p, local_files_only=True); m=VitsModel.from_pretrained(p, local_files_only=True); x=t('Muraho neza.', return_tensors='pt'); assert m(**x).waveform.numel()>0";
			task->result = RunKokoroPython(task->owner, python, L"-c " + QuoteWindowsArgument(code) + L" " + QuoteWindowsArgument(modelFolder), folder, logPath, L"Testing the Kinyarwanda model on CPU...", task->errorDetail);
		}
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Saving the Kinyarwanda installation status";
			HANDLE marker = CreateFileW(markerPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (marker == INVALID_HANDLE_VALUE) task->result = HRESULT_FROM_WIN32(GetLastError());
			else { const char ready[] = "ready"; DWORD written = 0; if (!WriteFile(marker, ready, sizeof(ready) - 1, &written, nullptr) || written != sizeof(ready) - 1) task->result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT); CloseHandle(marker); }
		}
		KinyarwandaSetupTask* completed = task.release();
		if (!PostMessageW(completed->owner, KinyarwandaSetupCompleteMessage, 0, reinterpret_cast<LPARAM>(completed))) delete completed;
		return 0;
	}

	void InstallKinyarwanda(HWND owner)
	{
		if (g_kinyarwandaSetupRunning) return;
		if (KinyarwandaRuntimeReady()) { SetStatus(L"Kinyarwanda MMS is already installed."); return; }
		if (MessageBoxW(owner, L"Install Meta's Kinyarwanda MMS speech model? This downloads a 145 MB model, a private Python runtime, and CPU-only libraries (several hundred MB total). Setup runs in the background.\n\nLicense: CC-BY-NC 4.0 (Attribution-NonCommercial). This model is for non-commercial use only; follow the model's attribution terms. Continue?", L"Kinyarwanda model license", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
		const std::wstring folder = GetKinyarwandaDirectory();
		ULARGE_INTEGER available{};
		if (folder.empty() || !GetDiskFreeSpaceExW(folder.c_str(), &available, nullptr, nullptr) || available.QuadPart < 2ULL * 1024 * 1024 * 1024)
		{
			MessageBoxW(owner, L"At least 2 GB of free space is recommended for the private CPU runtime and model. Free space and try again.", L"Not enough installation space", MB_OK | MB_ICONERROR);
			return;
		}
		auto task = std::unique_ptr<KinyarwandaSetupTask>(new (std::nothrow) KinyarwandaSetupTask);
		if (!task) { MessageBoxW(owner, L"Not enough memory to start model setup.", L"Setup failed", MB_OK | MB_ICONERROR); return; }
		task->owner = owner;
		g_kinyarwandaSetupRunning = true;
		EnableWindow(g_speechEngineCombo, FALSE);
		UpdateToolsStatus();
		SetStatus(L"Starting Kinyarwanda model setup...");
		HANDLE worker = CreateThread(nullptr, 0, KinyarwandaSetupWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			g_kinyarwandaSetupRunning = false;
			EnableWindow(g_speechEngineCombo, TRUE);
			UpdateToolsStatus();
			ShowDownloadError(owner, L"Starting the Kinyarwanda setup worker", HRESULT_FROM_WIN32(GetLastError()));
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteKinyarwandaSetup(KinyarwandaSetupTask* task)
	{
		std::unique_ptr<KinyarwandaSetupTask> completed(task);
		g_kinyarwandaSetupRunning = false;
		EnableWindow(g_speechEngineCombo, TRUE);
		UpdateToolsStatus();
		if (FAILED(task->result) || !KinyarwandaRuntimeReady())
		{
			std::wstring message = L"Kinyarwanda setup failed while " + task->failedStep + L".\n\n" + HResultMessage(task->result);
			if (!task->errorDetail.empty()) message += L"\n\n" + task->errorDetail;
			MessageBoxW(task->owner, message.c_str(), L"Kinyarwanda setup failed", MB_OK | MB_ICONERROR);
			UpdateCharacterCount();
			return;
		}
		g_speechEngineSelection = KinyarwandaEngineSelection;
		SendMessageW(g_speechEngineCombo, CB_SETCURSEL, g_speechEngineSelection, 0);
		SaveSettings(task->owner);
		UpdateSpeechEngineLabel();
		UpdateCharacterCount();
		SetStatus(L"Kinyarwanda MMS is ready. Speech runs locally on the CPU.");
	}

	void InstallKokoro(HWND owner, bool useOpenVino, int openVinoModel = 1)
	{
		if (g_kokoroSetupRunning)
		{
			return;
		}
		if (KokoroRuntimeReady(useOpenVino, openVinoModel))
		{
			SetStatus(useOpenVino ? L"Kokoro OpenVINO GPU engine is already installed." : L"Kokoro DirectML engine is already installed.");
			return;
		}
		const wchar_t* prompt = useOpenVino
			? (openVinoModel == 2
				? L"Install the official Kokoro OpenVINO FP16 model and Intel GPU runtime in a separate app-local Python environment? This downloads the FP16 model pack and required libraries. It does not install Python system-wide."
				: L"Install the official Kokoro OpenVINO INT8 model and Intel GPU runtime in a separate app-local Python environment? This downloads the quantized model pack and required libraries. It does not install Python system-wide.")
			: L"Install Kokoro using an app-local Python and DirectML runtime? The download includes a 156 MB fp16 voice model and 27 MB of voice data, plus the private runtime and libraries. It does not install Python system-wide.";
		if (MessageBoxW(owner, prompt,
			useOpenVino ? (openVinoModel == 2 ? L"Install Kokoro OpenVINO FP16" : L"Install Kokoro OpenVINO INT8") : L"Install Kokoro DirectML GPU engine",
			MB_YESNO | MB_ICONQUESTION) != IDYES)
		{
			return;
		}
		auto task = std::unique_ptr<KokoroSetupTask>(new (std::nothrow) KokoroSetupTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start Kokoro setup.", L"Kokoro setup failed", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		task->useOpenVino = useOpenVino;
		task->openVinoModel = openVinoModel;
		g_kokoroSetupRunning = true;
		EnableWindow(g_speechEngineCombo, FALSE);
		UpdateToolsStatus();
		SetStatus(useOpenVino
			? (openVinoModel == 2 ? L"Starting Kokoro OpenVINO FP16 model setup..." : L"Starting Kokoro OpenVINO INT8 model setup...")
			: L"Starting Kokoro DirectML app-local GPU runtime setup...");
		HANDLE worker = CreateThread(nullptr, 0, KokoroSetupWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			g_kokoroSetupRunning = false;
			EnableWindow(g_speechEngineCombo, TRUE);
			UpdateToolsStatus();
			UpdateCharacterCount();
			ShowDownloadError(owner, L"Starting the Kokoro setup worker", HRESULT_FROM_WIN32(GetLastError()));
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteKokoroSetup(KokoroSetupTask* task)
	{
		std::unique_ptr<KokoroSetupTask> completedTask(task);
		g_kokoroSetupRunning = false;
		UpdateToolsStatus();
		EnableWindow(g_speechEngineCombo, TRUE);
		if (FAILED(task->result) || !KokoroRuntimeReady(task->useOpenVino, task->openVinoModel))
		{
			UpdateSpeechEngineLabel();
			UpdateCharacterCount();
			SetStatus(L"Kokoro setup failed.");
			wchar_t code[32]{};
			swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(FAILED(task->result) ? task->result : HRESULT_FROM_WIN32(ERROR_INVALID_DATA)));
			std::wstring message = L"Kokoro setup failed while " + task->failedStep + L".\n\n" +
				HResultMessage(FAILED(task->result) ? task->result : HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
			if (task->useOpenVino && task->failedStep == L"Checking the official OpenVINO Kokoro model on the Intel GPU")
			{
				message += L"\n\nThe downloaded OpenVINO IR model could not be initialized on the Intel GPU. "
					L"The full diagnostic is included below; the model was not marked ready.";
			}
			if (!task->errorDetail.empty())
			{
				message += L"\n\n" + task->errorDetail;
			}
			if (FAILED(task->result) && task->result == HRESULT_FROM_WIN32(ERROR_WINHTTP_NAME_NOT_RESOLVED))
			{
				message += L"\n\nWindows could not resolve a download host. Check the internet connection, DNS settings, VPN, or firewall, then retry from Help.";
			}
			message += L"\nError: ";
			message += code;
			MessageBoxW(task->owner, message.c_str(), L"Kokoro setup failed", MB_OK | MB_ICONERROR);
			return;
		}
		g_speechEngineSelection = task->useOpenVino ? (task->openVinoModel == 2 ? 9 : 5) : 1;
		SendMessageW(g_speechEngineCombo, CB_SETCURSEL, g_speechEngineSelection, 0);
		UpdateSpeechEngineLabel();
		SaveSettings(task->owner);
		SetStatus(task->useOpenVino
			? (task->openVinoModel == 2
				? L"Kokoro OpenVINO FP16 setup complete. Try a short sample first."
				: L"Kokoro OpenVINO INT8 setup complete. Try a short sample first.")
			: L"Kokoro DirectML setup complete. Select a Kokoro voice and generate audio.");
		UpdateCharacterCount();
	}

	bool ChoosePiperExecutable(HWND owner)
	{
		wchar_t fileName[MAX_PATH]{};
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Piper executable (piper.exe)\0piper.exe\0Executable files (*.exe)\0*.exe\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog))
		{
			return false;
		}
		g_piperExecutable = fileName;
		SaveSettings(owner);
		SetStatus(L"Piper selected. Now choose a local .onnx voice model.");
		UpdateCharacterCount();
		return true;
	}

	bool ChooseVoiceModel(HWND owner)
	{
		wchar_t fileName[MAX_PATH]{};
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Piper voice model (*.onnx)\0*.onnx\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog))
		{
			return false;
		}

		const std::wstring configPath = std::wstring(fileName) + L".json";
		if (GetFileAttributesW(configPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			MessageBoxW(owner, L"This model's matching .onnx.json file was not found. Keep the model and its JSON file together.",
				L"Piper voice files missing", MB_OK | MB_ICONERROR);
			return false;
		}

		g_voiceModelPath = fileName;
		SaveSettings(owner);
		RefreshVoiceModelDropdown();
		UpdateSpeechEngineLabel();
		SetStatus(L"Local Piper voice ready.");
		UpdateCharacterCount();
		return true;
	}

	std::string ToUtf8(const std::wstring& text)
	{
		const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (length <= 0)
		{
			return {};
		}
		std::string utf8(static_cast<size_t>(length), '\0');
		if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.c_str(), -1, utf8.data(), length, nullptr, nullptr) <= 0)
		{
			return {};
		}
		utf8.pop_back();
		return utf8;
	}

	std::wstring CaptionTimingsPath(const std::wstring& wavPath)
	{
		return wavPath + L".captions.srt";
	}

	std::vector<CaptionCue> ReadCaptionTimings(const std::wstring& path)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file) return {};
		return ParseCaptions(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
	}

	// True when the timings saved with this WAV exist and cover its whole length.
	bool HasScriptCaptions(const std::wstring& wavPath, double audioDuration)
	{
		const std::vector<CaptionCue> cues = ReadCaptionTimings(CaptionTimingsPath(wavPath));
		return !cues.empty() && std::abs(cues.back().end - audioDuration) < 1.0;
	}

	// True when the first file is missing or older than the second.
	bool IsOlderThan(const std::wstring& path, const std::wstring& other)
	{
		WIN32_FILE_ATTRIBUTE_DATA first{}, second{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &first)) return true;
		if (!GetFileAttributesExW(other.c_str(), GetFileExInfoStandard, &second)) return false;
		return CompareFileTime(&first.ftLastWriteTime, &second.ftLastWriteTime) < 0;
	}


	HRESULT RunPiper(HWND owner, const std::wstring& executable, const std::wstring& modelPath,
		const std::wstring& text, const std::wstring& outputPath, int rate,
		std::wstring& failedStep, std::wstring& errorDetail)
	{
		DeleteFileW(CaptionTimingsPath(outputPath).c_str());
		if (executable.empty() || modelPath.empty())
		{
			return E_INVALIDARG;
		}

		failedStep = L"Converting the script to UTF-8";
		const std::string utf8Text = ToUtf8(text);
		if (utf8Text.empty())
		{
			return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
		}

		failedStep = L"Preparing the voice configuration for the installed Piper version";
		std::wstring compatibleConfigPath;
		const HRESULT configResult = CreateLegacyPiperConfig(owner, modelPath, compatibleConfigPath);
		if (FAILED(configResult))
		{
			return configResult;
		}

		const double lengthScale = 1.0 - static_cast<double>(rate) * 0.1;
		wchar_t scaleText[32]{};
		swprintf_s(scaleText, L"%.2f", lengthScale);
		std::wstring commandLine = L"\"" + executable + L"\" --model \"" + modelPath +
			L"\" --config \"" + compatibleConfigPath + L"\" --output_file \"" + outputPath + L"\" --length_scale " + scaleText;
		std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
		mutableCommand.push_back(L'\0');

		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE childInput = nullptr;
		HANDLE parentInput = nullptr;
		if (!CreatePipe(&childInput, &parentInput, &security, 0))
		{
			return HRESULT_FROM_WIN32(GetLastError());
		}
		SetHandleInformation(parentInput, HANDLE_FLAG_INHERIT, 0);
		HANDLE nullOutput = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
			&security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (nullOutput == INVALID_HANDLE_VALUE)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(childInput);
			CloseHandle(parentInput);
			return error;
		}
		const std::wstring logPath = outputPath + L".piper.log";
		HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (errorLog == INVALID_HANDLE_VALUE)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(childInput);
			CloseHandle(parentInput);
			CloseHandle(nullOutput);
			return error;
		}

		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = childInput;
		startup.hStdOutput = nullOutput;
		startup.hStdError = errorLog;
		PROCESS_INFORMATION process{};
		failedStep = L"Starting the local Piper engine";
		const BOOL created = StartProcess(executable.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS,
			nullptr, &startup, &process);
		CloseHandle(childInput);
		CloseHandle(nullOutput);
		CloseHandle(errorLog);
		if (!created)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(parentInput);
			DeleteFileW(logPath.c_str());
			return error;
		}

		failedStep = L"Sending text to the local voice model";
		const char* input = utf8Text.data();
		size_t remaining = utf8Text.size();
		HRESULT result = S_OK;
		while (remaining > 0)
		{
			const DWORD chunkSize = static_cast<DWORD>((std::min)(remaining, static_cast<size_t>(MAXDWORD)));
			DWORD written = 0;
			if (!WriteFile(parentInput, input, chunkSize, &written, nullptr) || written == 0)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
			input += written;
			remaining -= written;
		}
		CloseHandle(parentInput);

		failedStep = L"Waiting for Piper to finish speech synthesis";
		if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0)
		{
			result = HRESULT_FROM_WIN32(GetLastError());
		}
		else if (SUCCEEDED(result))
		{
			DWORD exitCode = 0;
			if (!GetExitCodeProcess(process.hProcess, &exitCode))
			{
				result = HRESULT_FROM_WIN32(GetLastError());
			}
			else if (exitCode != 0)
			{
				result = HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
			}
		}
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);

		if (FAILED(result))
		{
			HANDLE logFile = CreateFileW(logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (logFile != INVALID_HANDLE_VALUE)
			{
				const DWORD logSize = GetFileSize(logFile, nullptr);
				if (logSize > 0 && logSize < 65536)
				{
					std::vector<char> logBytes(logSize);
					DWORD bytesRead = 0;
					if (ReadFile(logFile, logBytes.data(), logSize, &bytesRead, nullptr) && bytesRead > 0)
					{
						const int charCount = MultiByteToWideChar(CP_UTF8, 0, logBytes.data(),
							static_cast<int>(bytesRead), nullptr, 0);
						if (charCount > 0)
						{
							errorDetail.resize(static_cast<size_t>(charCount));
							MultiByteToWideChar(CP_UTF8, 0, logBytes.data(), static_cast<int>(bytesRead),
								errorDetail.data(), charCount);
						}
					}
				}
				CloseHandle(logFile);
			}
		}
		DeleteFileW(logPath.c_str());

		if (SUCCEEDED(result))
		{
			WIN32_FILE_ATTRIBUTE_DATA fileInfo{};
			if (!GetFileAttributesExW(outputPath.c_str(), GetFileExInfoStandard, &fileInfo) ||
				fileInfo.nFileSizeLow <= 44)
			{
				result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				failedStep = L"Checking the generated WAV file";
			}
		}
		return result;
	}

	HRESULT NormalizeSpeechWav(const std::wstring& path)
	{
		std::ifstream input(path, std::ios::binary);
		if (!input) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		input.seekg(0, std::ios::end);
		const std::streamoff fileSize = input.tellg();
		if (fileSize < 44) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		input.seekg(0, std::ios::beg);
		char header[12]{};
		if (!input.read(header, sizeof(header)) || memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0)
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		auto readU16 = [](const unsigned char* bytes) -> unsigned short
		{
			return static_cast<unsigned short>(bytes[0] | (static_cast<unsigned short>(bytes[1]) << 8));
		};
		auto readU32 = [](const unsigned char* bytes) -> DWORD
		{
			return static_cast<DWORD>(bytes[0]) | (static_cast<DWORD>(bytes[1]) << 8) |
				(static_cast<DWORD>(bytes[2]) << 16) | (static_cast<DWORD>(bytes[3]) << 24);
		};
		unsigned short format = 0, channels = 0, bits = 0;
		std::streamoff dataOffset = 0;
		DWORD dataLength = 0;
		std::streamoff offset = 12;
		while (offset + 8 <= fileSize)
		{
			input.seekg(offset, std::ios::beg);
			unsigned char chunkHeader[8]{};
			if (!input.read(reinterpret_cast<char*>(chunkHeader), sizeof(chunkHeader))) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			const DWORD chunkSize = readU32(chunkHeader + 4);
			const std::streamoff chunkData = offset + 8;
			if (chunkData + chunkSize > fileSize) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
			if (memcmp(chunkHeader, "fmt ", 4) == 0)
			{
				if (chunkSize < 16) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				unsigned char formatData[16]{};
				if (!input.read(reinterpret_cast<char*>(formatData), sizeof(formatData))) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				format = readU16(formatData);
				channels = readU16(formatData + 2);
				bits = readU16(formatData + 14);
			}
			else if (memcmp(chunkHeader, "data", 4) == 0 && dataOffset == 0)
			{
				dataOffset = chunkData;
				dataLength = chunkSize;
			}
			offset = chunkData + chunkSize + (chunkSize & 1);
		}
		const DWORD blockAlign = static_cast<DWORD>(channels) * 2;
		if (format != 1 || channels == 0 || bits != 16 || dataOffset == 0 || dataLength < blockAlign || dataLength % blockAlign != 0)
			return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

		input.clear();
		input.seekg(dataOffset, std::ios::beg);
		std::vector<char> buffer(32768);
		double squareSum = 0.0;
		ULONGLONG activeSamples = 0;
		int peak = 0;
		DWORD remaining = dataLength;
		while (remaining > 0)
		{
			const DWORD amount = (std::min)(remaining, static_cast<DWORD>(buffer.size()));
			const DWORD alignedAmount = amount - (amount % 2);
			if (!input.read(buffer.data(), alignedAmount)) return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
			for (DWORD i = 0; i < alignedAmount; i += 2)
			{
				short sample = 0;
				memcpy(&sample, buffer.data() + i, sizeof(sample));
				const int magnitude = sample == SHRT_MIN ? SHRT_MAX + 1 : abs(static_cast<int>(sample));
				peak = (std::max)(peak, magnitude);
				if (magnitude >= 98)
				{
					squareSum += static_cast<double>(sample) * sample;
					++activeSamples;
				}
			}
			remaining -= alignedAmount;
		}
		if (activeSamples == 0 || peak == 0) return S_OK;
		const double rms = std::sqrt(squareSum / static_cast<double>(activeSamples)) / 32768.0;
		const double targetRms = 0.25118864315095801;   // -12 dBFS
		const double maxGain = 7.9432823472428150;   // +18 dB
		const double gain = (std::min)(maxGain, targetRms / rms);
		if (gain <= 1.01) return S_OK;

		input.close();
		std::fstream audio(path, std::ios::binary | std::ios::in | std::ios::out);
		if (!audio) return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
		// 120 samples per channel is 5 ms at 24 kHz.
		PeakLimiter limiter(gain, static_cast<size_t>(channels) * 120);
		const size_t blockBytes = static_cast<size_t>(channels) * 120 * sizeof(short);
		{
			std::vector<short> block(blockBytes / sizeof(short));
			audio.seekg(dataOffset, std::ios::beg);
			for (DWORD left = dataLength; left > 0;)
			{
				const DWORD amount = (std::min)(left, static_cast<DWORD>(blockBytes));
				if (!audio.read(reinterpret_cast<char*>(block.data()), amount)) return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
				limiter.AddPeak(block.data(), amount / sizeof(short));
				left -= amount;
			}
		}
		limiter.Prepare();
		remaining = dataLength;
		DWORD processed = 0;
		while (remaining > 0)
		{
			const DWORD amount = (std::min)(remaining, static_cast<DWORD>(buffer.size()));
			const DWORD alignedAmount = amount - (amount % 2);
			audio.seekg(dataOffset + processed, std::ios::beg);
			if (!audio.read(buffer.data(), alignedAmount)) return HRESULT_FROM_WIN32(ERROR_READ_FAULT);
			for (DWORD i = 0; i < alignedAmount; i += 2)
			{
				short sample = 0;
				memcpy(&sample, buffer.data() + i, sizeof(sample));
				const short output = limiter.Process(sample, (processed + i) / sizeof(short));
				memcpy(buffer.data() + i, &output, sizeof(output));
			}
			audio.seekp(dataOffset + processed, std::ios::beg);
			if (!audio.write(buffer.data(), alignedAmount)) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
			remaining -= alignedAmount;
			processed += alignedAmount;
		}
		return S_OK;
	}

	struct PodcastSegment
	{
		bool host = true;
		std::wstring text;
		DWORD pauseAfterFrames = 2880;
	};

	std::wstring TrimScriptLine(std::wstring line)
	{
		const size_t first = line.find_first_not_of(L" \t\r");
		if (first == std::wstring::npos) return {};
		const size_t last = line.find_last_not_of(L" \t\r");
		return line.substr(first, last - first + 1);
	}

	bool ParsePodcastSegments(const std::wstring& text, std::vector<PodcastSegment>& segments, std::wstring& error)
	{
		std::wistringstream lines(text);
		std::wstring line;
		PodcastSegment current;
		bool hasSpeaker = false;
		while (std::getline(lines, line))
		{
			line = TrimScriptLine(line);
			if (line.rfind(L"## ", 0) == 0) line = TrimScriptLine(line.substr(3));
			if (line.empty()) continue;
			if (line.size() >= 8 && line.front() == L'[' && line.back() == L']' && _wcsnicmp(line.c_str() + 1, L"pause:", 6) == 0)
			{
				const std::wstring durationText = TrimScriptLine(line.substr(7, line.size() - 8));
				wchar_t* end = nullptr;
				const double seconds = wcstod(durationText.c_str(), &end);
				if (!hasSpeaker || current.text.empty() || end == durationText.c_str() || *end != L'\0' ||
					!std::isfinite(seconds) || seconds < 0.0 || seconds > 10.0)
				{
					error = L"Use [pause: seconds] after a speaker line, with a value from 0 to 10 (for example [pause: 1.5]).";
					return false;
				}
				current.pauseAfterFrames = static_cast<DWORD>(std::llround(seconds * 24000.0));
				continue;
			}
			const size_t colon = line.find(L':');
			const std::wstring speaker = colon == std::wstring::npos ? L"" : TrimScriptLine(line.substr(0, colon));
			const bool host = _wcsicmp(speaker.c_str(), L"Host") == 0;
			const bool guest = _wcsicmp(speaker.c_str(), L"Guest") == 0;
			if (host || guest)
			{
				if (hasSpeaker && !current.text.empty()) segments.push_back(std::move(current));
				current = PodcastSegment{};
				current.host = host;
				current.text = TrimScriptLine(line.substr(colon + 1));
				hasSpeaker = true;
			}
			else if (hasSpeaker)
			{
				if (!current.text.empty()) current.text += L" ";
				current.text += line;
			}
			else
			{
				error = L"Podcast lines must begin with Host: or Guest:.";
				return false;
			}
		}
		if (hasSpeaker && !current.text.empty()) segments.push_back(std::move(current));
		if (segments.empty())
		{
			error = L"Add dialogue after at least one Host: or Guest: label.";
			return false;
		}
		return true;
	}

	bool ReadPcmWave(const std::wstring& path, std::vector<short>& samples)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;
		std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (bytes.size() < 44 || memcmp(bytes.data(), "RIFF", 4) != 0 || memcmp(bytes.data() + 8, "WAVE", 4) != 0) return false;
		auto readU16 = [&bytes](size_t offset) -> unsigned short
		{
			return static_cast<unsigned short>(bytes[offset] | (static_cast<unsigned short>(bytes[offset + 1]) << 8));
		};
		auto readU32 = [&bytes](size_t offset) -> DWORD
		{
			return static_cast<DWORD>(bytes[offset]) | (static_cast<DWORD>(bytes[offset + 1]) << 8) |
				(static_cast<DWORD>(bytes[offset + 2]) << 16) | (static_cast<DWORD>(bytes[offset + 3]) << 24);
		};
		unsigned short format = 0, channels = 0, bits = 0;
		DWORD sampleRate = 0;
		size_t dataOffset = 0, dataLength = 0;
		for (size_t offset = 12; offset + 8 <= bytes.size();)
		{
			const DWORD chunkSize = readU32(offset + 4);
			const size_t chunkData = offset + 8;
			if (chunkSize > bytes.size() - chunkData) return false;
			if (memcmp(bytes.data() + offset, "fmt ", 4) == 0 && chunkSize >= 16)
			{
				format = readU16(chunkData);
				channels = readU16(chunkData + 2);
				sampleRate = readU32(chunkData + 4);
				bits = readU16(chunkData + 14);
			}
			else if (memcmp(bytes.data() + offset, "data", 4) == 0)
			{
				dataOffset = chunkData;
				dataLength = chunkSize;
			}
			offset = chunkData + chunkSize + (chunkSize & 1);
		}
		if (format != 1 || (channels != 1 && channels != 2) || bits != 16 || sampleRate == 0 || dataLength < channels * 2 || dataLength % (channels * 2) != 0) return false;
		const size_t frames = dataLength / (channels * 2);
		const size_t outputFrames = static_cast<size_t>(std::llround(static_cast<double>(frames) * 24000.0 / sampleRate));
		if (outputFrames > static_cast<size_t>(MAXDWORD) / 2) return false;
		auto monoSample = [&bytes, dataOffset, channels](size_t frame) -> double
		{
			short left = 0, right = 0;
			memcpy(&left, bytes.data() + dataOffset + frame * channels * 2, sizeof(left));
			if (channels == 2)
			{
				memcpy(&right, bytes.data() + dataOffset + frame * channels * 2 + 2, sizeof(right));
				return (static_cast<double>(left) + right) * 0.5;
			}
			return left;
		};
		samples.resize(outputFrames);
		for (size_t i = 0; i < outputFrames; ++i)
		{
			const double position = static_cast<double>(i) * sampleRate / 24000.0;
			const size_t first = (std::min)(static_cast<size_t>(position), frames - 1);
			const size_t second = (std::min)(first + 1, frames - 1);
			const double value = monoSample(first) + (monoSample(second) - monoSample(first)) * (position - first);
			samples[i] = static_cast<short>((std::max)(-32768.0, (std::min)(32767.0, value)));
		}
		return !samples.empty();
	}

	void WriteLittleEndian(std::ofstream& file, DWORD value)
	{
		const unsigned char bytes[4] = { static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
			static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24) };
		file.write(reinterpret_cast<const char*>(bytes), sizeof(bytes));
	}

	bool WritePodcastWave(const std::wstring& path, const std::vector<std::vector<short>>& turns,
		const std::vector<DWORD>& pausesAfterFrames)
	{
		const size_t maximumFrames = (static_cast<size_t>(MAXDWORD) - 36) / 2;
		size_t totalFrames = 0;
		for (size_t i = 0; i < turns.size(); ++i)
		{
			if (turns[i].size() > maximumFrames - totalFrames) return false;
			totalFrames += turns[i].size();
			if (i + 1 < turns.size())
			{
				const DWORD pauseFrames = i < pausesAfterFrames.size() ? pausesAfterFrames[i] : 2880;
				if (pauseFrames > maximumFrames - totalFrames) return false;
				totalFrames += pauseFrames;
			}
		}
		const DWORD dataSize = static_cast<DWORD>(totalFrames * 2);
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file) return false;
		file.write("RIFF", 4);
		WriteLittleEndian(file, 36 + dataSize);
		file.write("WAVEfmt ", 8);
		WriteLittleEndian(file, 16);
		const unsigned char format[4] = { 1, 0, 1, 0 };
		file.write(reinterpret_cast<const char*>(format), sizeof(format));
		WriteLittleEndian(file, 24000);
		WriteLittleEndian(file, 48000);
		const unsigned char alignment[4] = { 2, 0, 16, 0 };
		file.write(reinterpret_cast<const char*>(alignment), sizeof(alignment));
		file.write("data", 4);
		WriteLittleEndian(file, dataSize);
		const std::vector<short> silence(4096, 0);
		for (size_t i = 0; i < turns.size(); ++i)
		{
			file.write(reinterpret_cast<const char*>(turns[i].data()), static_cast<std::streamsize>(turns[i].size() * sizeof(short)));
			if (i + 1 < turns.size())
			{
				DWORD remainingSilence = i < pausesAfterFrames.size() ? pausesAfterFrames[i] : 2880;
				while (remainingSilence > 0 && file)
				{
					const DWORD chunkFrames = (std::min)(remainingSilence, static_cast<DWORD>(silence.size()));
					file.write(reinterpret_cast<const char*>(silence.data()), static_cast<std::streamsize>(chunkFrames * sizeof(short)));
					remainingSilence -= chunkFrames;
				}
			}
		}
		return file.good();
	}

	struct AudioMakeProject
	{
		std::wstring script;
		std::wstring narration;
		std::wstring audioPath;
		std::wstring piperExecutable;
		std::wstring voiceModelPath;
		std::wstring ffmpegExecutable;
		std::wstring backgroundAudioPath;
		DWORD engine = 0;
		int rate = 0;
		int videoFormat = 0;
		double musicVolume = 0.06;
		bool normalizeAudio = true;
		bool fadeMusic = true;
		std::wstring titleText;
		std::wstring customCaptionPath;
		std::wstring transition = L"fade";
		bool transitionsEnabled = true;
		int captionFontSize = 26;
		int captionMarginV = 60;
		int captionColor = 0;
		std::vector<AudioTrack> additionalAudioTracks;
		std::vector<VideoScene> scenes;
		std::vector<double> sceneTimingWeights;
		bool podcastMode = false;
		DWORD hostVoice = 0;
		DWORD guestVoice = 3;
		DWORD hostEngine = 1;
		DWORD guestEngine = 1;
		bool audioPodcastMode = false;
		DWORD audioHostVoice = 0;
		DWORD audioGuestVoice = 3;
		DWORD audioHostEngine = 1;
		DWORD audioGuestEngine = 1;
	};

	bool WriteProjectString(std::ofstream& file, const std::wstring& value)
	{
		if (value.size() > 2000000)
		{
			return false;
		}
		const DWORD length = static_cast<DWORD>(value.size());
		file.write(reinterpret_cast<const char*>(&length), sizeof(length));
		if (length > 0)
		{
			file.write(reinterpret_cast<const char*>(value.data()), static_cast<std::streamsize>(length * sizeof(wchar_t)));
		}
		return file.good();
	}

	bool ReadProjectString(std::ifstream& file, std::wstring& value)
	{
		DWORD length = 0;
		if (!file.read(reinterpret_cast<char*>(&length), sizeof(length)) || length > 2000000)
		{
			return false;
		}
		value.resize(length);
		return length == 0 || static_cast<bool>(file.read(reinterpret_cast<char*>(value.data()),
			static_cast<std::streamsize>(length * sizeof(wchar_t))));
	}

	std::wstring GetAutosavePath()
	{
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty()) return {};
		const size_t slash = downloads.find_last_of(L"\\/");
		return slash == std::wstring::npos ? std::wstring() : downloads.substr(0, slash) + L"\\autosave.bin";
	}

	void SaveAutosave()
	{
		if (!g_editor || !g_editorDirty) return;
		const int length = GetWindowTextLengthW(g_editor);
		std::vector<wchar_t> text(static_cast<size_t>(length) + 1);
		GetWindowTextW(g_editor, text.data(), static_cast<int>(text.size()));
		const std::wstring path = GetAutosavePath();
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!path.empty() && file && WriteProjectString(file, text.data()) && file.good())
		{
			g_editorDirty = false;
		}
	}

	void RestoreAutosave(HWND owner)
	{
		const std::wstring path = GetAutosavePath();
		if (path.empty()) return;
		std::ifstream file(path, std::ios::binary);
		std::wstring savedText;
		if (!file || !ReadProjectString(file, savedText) || savedText.empty()) return;
		if (MessageBoxW(owner, L"A recovered script from your previous session is available. Restore it?",
			L"Recover autosaved script", MB_YESNO | MB_ICONQUESTION) == IDYES)
		{
			SetWindowTextW(g_editor, savedText.c_str());
			g_editorDirty = true;
			SetStatus(L"Recovered your autosaved script.");
		}
	}

	bool ChooseProjectPath(HWND owner, bool save, std::wstring& path)
	{
		wchar_t fileName[MAX_PATH] = L"project.audiomake";
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Audio Make project (*.audiomake)\0*.audiomake\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.lpstrDefExt = L"audiomake";
		dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
		const BOOL selected = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
		if (!selected)
		{
			return false;
		}
		path = fileName;
		return true;
	}

	void SaveProject(HWND owner)
	{
		if (g_exportQueueRunning || g_voiceDownloadRunning || g_ffmpegSetupRunning || g_kokoroSetupRunning || g_whisperSetupRunning)
		{
			MessageBoxW(owner, L"Wait until queued exports or downloads finish before saving a project.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		std::wstring path;
		if (!ChooseProjectPath(owner, true, path))
		{
			return;
		}
		const int length = GetWindowTextLengthW(g_editor);
		std::vector<wchar_t> text(static_cast<size_t>(length) + 1);
		GetWindowTextW(g_editor, text.data(), static_cast<int>(text.size()));
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		const char signature[16] = { 'A','U','D','I','O','M','A','K','E','P','R','O','J','E','C','T' };
		const DWORD version = 11;
		const DWORD sceneCount = static_cast<DWORD>(g_videoScenes.size());
		const DWORD audioTrackCount = static_cast<DWORD>(g_additionalAudioTracks.size());
		bool succeeded = file && g_videoScenes.size() <= MaxVideoScenes && g_additionalAudioTracks.size() <= 3;
		if (succeeded)
		{
			file.write(signature, sizeof(signature));
			file.write(reinterpret_cast<const char*>(&version), sizeof(version));
			succeeded = WriteProjectString(file, text.data()) && WriteProjectString(file, g_lastNarration) &&
				WriteProjectString(file, g_lastAudioPath) && WriteProjectString(file, g_piperExecutable) &&
				WriteProjectString(file, g_voiceModelPath) && WriteProjectString(file, g_ffmpegExecutable) &&
				WriteProjectString(file, g_backgroundAudioPath);
			if (succeeded)
			{
				const int speakingRate = static_cast<int>(SendMessageW(g_rateSlider, TBM_GETPOS, 0, 0));
				file.write(reinterpret_cast<const char*>(&g_speechEngineSelection), sizeof(g_speechEngineSelection));
				file.write(reinterpret_cast<const char*>(&speakingRate), sizeof(speakingRate));
				file.write(reinterpret_cast<const char*>(&g_videoFormat), sizeof(g_videoFormat));
				file.write(reinterpret_cast<const char*>(&g_musicVolume), sizeof(g_musicVolume));
				const BYTE normalizeAudio = g_normalizeAudio ? 1 : 0;
				const BYTE fadeMusic = g_fadeMusic ? 1 : 0;
				file.write(reinterpret_cast<const char*>(&normalizeAudio), sizeof(normalizeAudio));
				file.write(reinterpret_cast<const char*>(&fadeMusic), sizeof(fadeMusic));
				const BYTE podcastMode = g_podcastMode ? 1 : 0;
				file.write(reinterpret_cast<const char*>(&podcastMode), sizeof(podcastMode));
				file.write(reinterpret_cast<const char*>(&g_hostVoiceSelection), sizeof(g_hostVoiceSelection));
				file.write(reinterpret_cast<const char*>(&g_guestVoiceSelection), sizeof(g_guestVoiceSelection));
				const BYTE audioPodcastMode = g_lastAudioPodcastMode ? 1 : 0;
				file.write(reinterpret_cast<const char*>(&audioPodcastMode), sizeof(audioPodcastMode));
				file.write(reinterpret_cast<const char*>(&g_lastAudioHostVoice), sizeof(g_lastAudioHostVoice));
				file.write(reinterpret_cast<const char*>(&g_lastAudioGuestVoice), sizeof(g_lastAudioGuestVoice));
				file.write(reinterpret_cast<const char*>(&g_hostEngineSelection), sizeof(g_hostEngineSelection));
				file.write(reinterpret_cast<const char*>(&g_guestEngineSelection), sizeof(g_guestEngineSelection));
				file.write(reinterpret_cast<const char*>(&g_lastAudioHostEngine), sizeof(g_lastAudioHostEngine));
				file.write(reinterpret_cast<const char*>(&g_lastAudioGuestEngine), sizeof(g_lastAudioGuestEngine));
				file.write(reinterpret_cast<const char*>(&sceneCount), sizeof(sceneCount));
				succeeded = file.good();
			}
			for (size_t i = 0; i < g_videoScenes.size(); ++i)
			{
				const auto& scene = g_videoScenes[i];
				const BYTE isVideo = scene.isVideo ? 1 : 0;
				file.write(reinterpret_cast<const char*>(&isVideo), sizeof(isVideo));
				succeeded = succeeded && WriteProjectString(file, scene.path);
				const double timingWeight = i < g_sceneTimingWeights.size() ? g_sceneTimingWeights[i] : 0.0;
				file.write(reinterpret_cast<const char*>(&timingWeight), sizeof(timingWeight));
				file.write(reinterpret_cast<const char*>(&scene.brightness), sizeof(scene.brightness));
				file.write(reinterpret_cast<const char*>(&scene.zoom), sizeof(scene.zoom));
				file.write(reinterpret_cast<const char*>(&scene.trimStartSeconds), sizeof(scene.trimStartSeconds));
				file.write(reinterpret_cast<const char*>(&scene.trimEndSeconds), sizeof(scene.trimEndSeconds));
				succeeded = succeeded && file.good();
			}
			if (succeeded)
			{
				succeeded = WriteProjectString(file, g_titleText) && WriteProjectString(file, g_customCaptionPath) &&
					WriteProjectString(file, g_videoTransition);
				const BYTE transitionsEnabled = g_videoTransitionsEnabled ? 1 : 0;
				file.write(reinterpret_cast<const char*>(&transitionsEnabled), sizeof(transitionsEnabled));
				file.write(reinterpret_cast<const char*>(&audioTrackCount), sizeof(audioTrackCount));
				for (const auto& track : g_additionalAudioTracks)
				{
					succeeded = succeeded && WriteProjectString(file, track.path);
					file.write(reinterpret_cast<const char*>(&track.volume), sizeof(track.volume));
					file.write(reinterpret_cast<const char*>(&track.delaySeconds), sizeof(track.delaySeconds));
					file.write(reinterpret_cast<const char*>(&track.fadeInSeconds), sizeof(track.fadeInSeconds));
					file.write(reinterpret_cast<const char*>(&track.fadeOutSeconds), sizeof(track.fadeOutSeconds));
					succeeded = succeeded && file.good();
				}
				file.write(reinterpret_cast<const char*>(&g_captionFontSize), sizeof(g_captionFontSize));
				file.write(reinterpret_cast<const char*>(&g_captionMarginV), sizeof(g_captionMarginV));
				file.write(reinterpret_cast<const char*>(&g_captionColor), sizeof(g_captionColor));
				succeeded = succeeded && file.good();
			}
		}
		if (!succeeded || !file.good())
		{
			MessageBoxW(owner, L"The project could not be saved. Check available disk space and try another location.",
				L"Save project failed", MB_OK | MB_ICONERROR);
			return;
		}
		g_editorDirty = false;
		const std::wstring autosavePath = GetAutosavePath();
		if (!autosavePath.empty()) DeleteFileW(autosavePath.c_str());
		SetStatus(L"Project saved. You can reopen it from File → Open project.");
	}

	void NewProject(HWND owner)
	{
		if (g_audioGenerationRunning || g_videoGenerationRunning || g_exportQueueRunning ||
			g_voiceDownloadRunning || g_ffmpegSetupRunning || g_kokoroSetupRunning || g_whisperSetupRunning)
		{
			MessageBoxW(owner, L"Wait until the current generation or setup task finishes before starting a new project.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const bool hasCurrentProjectContent = g_editorDirty || !ReadCurrentScript().empty() ||
			!g_videoScenes.empty() || !g_lastAudioPath.empty();
		if (hasCurrentProjectContent && MessageBoxW(owner, L"Start a new project? Save the current project first if you want to keep its script, scenes, and narration settings.",
			L"New project", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}
		SetWindowTextW(g_editor, L"");
		g_lastNarration.clear();
		g_lastAudioPath.clear();
		g_videoScenes.clear();
		g_sceneTimingWeights.clear();
		g_backgroundAudioPath.clear();
		g_additionalAudioTracks.clear();
		g_titleText.clear();
		g_customCaptionPath.clear();
		g_videoTransition = L"fade";
		g_videoTransitionsEnabled = true;
		g_captionFontSize = 26;
		g_captionMarginV = 60;
		g_captionColor = 0;
		g_podcastMode = false;
		g_hostVoiceSelection = 0;
		g_guestVoiceSelection = 3;
		g_lastAudioPodcastMode = false;
		g_lastAudioHostVoice = 0;
		g_lastAudioGuestVoice = 3;
		g_hostEngineSelection = 1;
		g_guestEngineSelection = 1;
		g_lastAudioHostEngine = 1;
		g_lastAudioGuestEngine = 1;
		if (g_hostEngineCombo) SendMessageW(g_hostEngineCombo, CB_SETCURSEL, g_hostEngineSelection, 0);
		if (g_guestEngineCombo) SendMessageW(g_guestEngineCombo, CB_SETCURSEL, g_guestEngineSelection, 0);
		if (g_podcastModeCheck) SendMessageW(g_podcastModeCheck, BM_SETCHECK, BST_UNCHECKED, 0);
		if (g_hostVoiceCombo) SendMessageW(g_hostVoiceCombo, CB_SETCURSEL, g_hostVoiceSelection, 0);
		if (g_guestVoiceCombo) SendMessageW(g_guestVoiceCombo, CB_SETCURSEL, g_guestVoiceSelection, 0);
		UpdatePodcastControls();
		LayoutControls(owner);
		SendMessageW(g_rateSlider, TBM_SETPOS, TRUE, 0);
		SendMessageW(owner, WM_HSCROLL, 0, reinterpret_cast<LPARAM>(g_rateSlider));
		SetWindowTextW(g_imagesButton, L"Choose scenes...");
		SetWindowTextW(g_backgroundAudioButton, L"Choose music...");
		EnableWindow(g_previewButton, FALSE);
		g_editorDirty = true;
		SaveAutosave();
		SaveSettings(owner);
		UpdateCharacterCount();
		SetFocus(g_editor);
		SetStatus(L"New project ready. Write your script or enable Podcast mode to start.");
	}

	void LoadProject(HWND owner)
	{
		if (g_audioGenerationRunning || g_videoGenerationRunning || g_exportQueueRunning || g_voiceDownloadRunning || g_ffmpegSetupRunning || g_kokoroSetupRunning || g_whisperSetupRunning)
		{
			MessageBoxW(owner, L"Wait until current generation, queued exports, or downloads finish before opening a project.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		std::wstring path;
		if (!ChooseProjectPath(owner, false, path))
		{
			return;
		}
		std::ifstream file(path, std::ios::binary);
		AudioMakeProject project;
		char signature[16]{};
		const char expected[16] = { 'A','U','D','I','O','M','A','K','E','P','R','O','J','E','C','T' };
		DWORD version = 0;
		DWORD sceneCount = 0;
		bool valid = file && static_cast<bool>(file.read(signature, sizeof(signature))) &&
			memcmp(signature, expected, sizeof(signature)) == 0 &&
			static_cast<bool>(file.read(reinterpret_cast<char*>(&version), sizeof(version))) &&
			(version >= 1 && version <= 11);
		if (valid)
		{
			valid = ReadProjectString(file, project.script) && ReadProjectString(file, project.narration) &&
				ReadProjectString(file, project.audioPath) && ReadProjectString(file, project.piperExecutable) &&
				ReadProjectString(file, project.voiceModelPath) && ReadProjectString(file, project.ffmpegExecutable) &&
				ReadProjectString(file, project.backgroundAudioPath) &&
				static_cast<bool>(file.read(reinterpret_cast<char*>(&project.engine), sizeof(project.engine))) && project.engine <= KinyarwandaEngineSelection;
			if (valid && version >= 2)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&project.rate), sizeof(project.rate))) &&
					project.rate >= -5 && project.rate <= 5;
			}
			if (valid && version >= 3)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&project.videoFormat), sizeof(project.videoFormat))) &&
					project.videoFormat >= 0 && project.videoFormat <= 2;
			}
			if (valid && version >= 4)
			{
				BYTE normalizeAudio = 0;
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&project.musicVolume), sizeof(project.musicVolume))) &&
					std::isfinite(project.musicVolume) && project.musicVolume >= 0.0 && project.musicVolume <= 1.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&normalizeAudio), sizeof(normalizeAudio))) && normalizeAudio <= 1;
				project.normalizeAudio = normalizeAudio != 0;
				if (valid && version >= 5)
				{
					BYTE fadeMusic = 0;
					valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&fadeMusic), sizeof(fadeMusic))) && fadeMusic <= 1;
					project.fadeMusic = fadeMusic != 0;
				}
			}
			if (valid && version >= 6)
			{
				BYTE podcastMode = 0;
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&podcastMode), sizeof(podcastMode))) && podcastMode <= 1 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.hostVoice), sizeof(project.hostVoice))) && project.hostVoice <= 3 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.guestVoice), sizeof(project.guestVoice))) && project.guestVoice <= 3;
				project.podcastMode = podcastMode != 0;
			}
			if (valid && version >= 7)
			{
				BYTE audioPodcastMode = 0;
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&audioPodcastMode), sizeof(audioPodcastMode))) && audioPodcastMode <= 1 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.audioHostVoice), sizeof(project.audioHostVoice))) && project.audioHostVoice <= 3 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.audioGuestVoice), sizeof(project.audioGuestVoice))) && project.audioGuestVoice <= 3;
				project.audioPodcastMode = audioPodcastMode != 0;
			}
			if (valid && version >= 8)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&project.hostEngine), sizeof(project.hostEngine))) && project.hostEngine <= 3 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.guestEngine), sizeof(project.guestEngine))) && project.guestEngine <= 3 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.audioHostEngine), sizeof(project.audioHostEngine))) && project.audioHostEngine <= 3 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.audioGuestEngine), sizeof(project.audioGuestEngine))) && project.audioGuestEngine <= 3;
			}
			valid = valid && static_cast<bool>(file.read(reinterpret_cast<char*>(&sceneCount), sizeof(sceneCount))) && sceneCount <= MaxVideoScenes;
		}
		for (DWORD i = 0; valid && i < sceneCount; ++i)
		{
			BYTE isVideo = 0;
			VideoScene scene;
			valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&isVideo), sizeof(isVideo))) && isVideo <= 1 &&
				ReadProjectString(file, scene.path);
			scene.isVideo = isVideo != 0;
			double timingWeight = 0.0;
			if (valid && version >= 3)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&timingWeight), sizeof(timingWeight))) &&
					std::isfinite(timingWeight) && timingWeight >= 0.0 && timingWeight <= 100000.0;
			}
			if (valid && version >= 9)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&scene.brightness), sizeof(scene.brightness))) &&
					std::isfinite(scene.brightness) && scene.brightness >= -1.0 && scene.brightness <= 1.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&scene.zoom), sizeof(scene.zoom))) &&
					std::isfinite(scene.zoom) && scene.zoom >= 1.0 && scene.zoom <= 2.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&scene.trimStartSeconds), sizeof(scene.trimStartSeconds))) &&
					std::isfinite(scene.trimStartSeconds) && scene.trimStartSeconds >= 0.0 && scene.trimStartSeconds <= 86400.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&scene.trimEndSeconds), sizeof(scene.trimEndSeconds))) &&
					std::isfinite(scene.trimEndSeconds) && scene.trimEndSeconds >= 0.0 && scene.trimEndSeconds <= 86400.0 &&
					(scene.trimEndSeconds == 0.0 || scene.trimEndSeconds > scene.trimStartSeconds);
			}
			if (valid)
			{
				project.scenes.push_back(std::move(scene));
				if (version >= 3) project.sceneTimingWeights.push_back(timingWeight);
			}
		}
		if (valid && version >= 9)
		{
			DWORD additionalTrackCount = 0;
			valid = ReadProjectString(file, project.titleText) && ReadProjectString(file, project.customCaptionPath) &&
				ReadProjectString(file, project.transition) &&
				(project.transition == L"fade" || project.transition == L"wipeleft" || project.transition == L"smoothleft");
			if (valid && version >= 10)
			{
				BYTE transitionsEnabled = 0;
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&transitionsEnabled), sizeof(transitionsEnabled))) && transitionsEnabled <= 1;
				project.transitionsEnabled = transitionsEnabled != 0;
			}
			valid = valid && static_cast<bool>(file.read(reinterpret_cast<char*>(&additionalTrackCount), sizeof(additionalTrackCount))) &&
				additionalTrackCount <= 3;
			for (DWORD i = 0; valid && i < additionalTrackCount; ++i)
			{
				AudioTrack track;
				valid = ReadProjectString(file, track.path) &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&track.volume), sizeof(track.volume))) &&
					std::isfinite(track.volume) && track.volume >= 0.0 && track.volume <= 1.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&track.delaySeconds), sizeof(track.delaySeconds))) &&
					std::isfinite(track.delaySeconds) && track.delaySeconds >= 0.0 && track.delaySeconds <= 3600.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&track.fadeInSeconds), sizeof(track.fadeInSeconds))) &&
					std::isfinite(track.fadeInSeconds) && track.fadeInSeconds >= 0.0 && track.fadeInSeconds <= 600.0 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&track.fadeOutSeconds), sizeof(track.fadeOutSeconds))) &&
					std::isfinite(track.fadeOutSeconds) && track.fadeOutSeconds >= 0.0 && track.fadeOutSeconds <= 600.0;
				if (valid) project.additionalAudioTracks.push_back(std::move(track));
			}
			if (valid && version >= 11)
			{
				valid = static_cast<bool>(file.read(reinterpret_cast<char*>(&project.captionFontSize), sizeof(project.captionFontSize))) &&
					project.captionFontSize >= 14 && project.captionFontSize <= 72 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.captionMarginV), sizeof(project.captionMarginV))) &&
					project.captionMarginV >= 0 && project.captionMarginV <= 400 &&
					static_cast<bool>(file.read(reinterpret_cast<char*>(&project.captionColor), sizeof(project.captionColor))) &&
					project.captionColor >= 0 && project.captionColor <= 1;
			}
		}
		if (valid && std::none_of(project.sceneTimingWeights.begin(), project.sceneTimingWeights.end(),
			[](double weight) { return weight > 0.0; }))
		{
			project.sceneTimingWeights.clear();
		}
		if (!valid)
		{
			MessageBoxW(owner, L"This is not a valid Audio Make project or it uses an unsupported version.",
				L"Open project failed", MB_OK | MB_ICONERROR);
			return;
		}
		g_piperExecutable = std::move(project.piperExecutable);
		g_voiceModelPath = std::move(project.voiceModelPath);
		g_ffmpegExecutable = std::move(project.ffmpegExecutable);
		g_backgroundAudioPath = std::move(project.backgroundAudioPath);
		g_additionalAudioTracks = std::move(project.additionalAudioTracks);
		g_titleText = std::move(project.titleText);
		g_customCaptionPath = std::move(project.customCaptionPath);
		g_videoTransition = project.transition;
		g_videoTransitionsEnabled = project.transitionsEnabled;
		g_captionFontSize = project.captionFontSize;
		g_captionMarginV = project.captionMarginV;
		g_captionColor = project.captionColor;
		g_speechEngineSelection = project.engine;
		g_videoFormat = project.videoFormat;
		g_musicVolume = project.musicVolume;
		g_normalizeAudio = project.normalizeAudio;
		g_fadeMusic = project.fadeMusic;
		g_sceneTimingWeights = std::move(project.sceneTimingWeights);
		g_videoScenes = std::move(project.scenes);
		g_podcastMode = project.podcastMode;
		g_hostVoiceSelection = project.hostVoice;
		g_guestVoiceSelection = project.guestVoice;
		g_hostEngineSelection = project.hostEngine;
		g_guestEngineSelection = project.guestEngine;
		g_lastAudioPodcastMode = project.audioPodcastMode;
		g_lastAudioHostVoice = project.audioHostVoice;
		g_lastAudioGuestVoice = project.audioGuestVoice;
		g_lastAudioHostEngine = project.audioHostEngine;
		g_lastAudioGuestEngine = project.audioGuestEngine;
		if (g_podcastModeCheck) SendMessageW(g_podcastModeCheck, BM_SETCHECK, g_podcastMode ? BST_CHECKED : BST_UNCHECKED, 0);
		if (g_hostVoiceCombo) SendMessageW(g_hostVoiceCombo, CB_SETCURSEL, g_hostVoiceSelection, 0);
		if (g_guestVoiceCombo) SendMessageW(g_guestVoiceCombo, CB_SETCURSEL, g_guestVoiceSelection, 0);
		if (g_hostEngineCombo) SendMessageW(g_hostEngineCombo, CB_SETCURSEL, g_hostEngineSelection, 0);
		if (g_guestEngineCombo) SendMessageW(g_guestEngineCombo, CB_SETCURSEL, g_guestEngineSelection, 0);
		UpdatePodcastControls();
		LayoutControls(owner);
		g_lastNarration = std::move(project.narration);
		g_lastAudioPath = std::move(project.audioPath);
		if (!g_lastAudioPath.empty() && GetFileAttributesW(g_lastAudioPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			g_lastAudioPath.clear();
			g_lastNarration.clear();
		}
		SetWindowTextW(g_editor, project.script.c_str());
		g_editorDirty = true;
		SaveAutosave();
		RefreshVoiceModelDropdown();
		SendMessageW(g_rateSlider, TBM_SETPOS, TRUE, project.rate);
		SendMessageW(owner, WM_HSCROLL, 0, reinterpret_cast<LPARAM>(g_rateSlider));
		SendMessageW(g_speechEngineCombo, CB_SETCURSEL, g_speechEngineSelection, 0);
		UpdateSpeechEngineLabel();
		SetWindowTextW(g_ffmpegButton, g_ffmpegExecutable.empty() ? L"Set FFmpeg..." : L"FFmpeg ready");
		SetWindowTextW(g_backgroundAudioButton, g_backgroundAudioPath.empty() ? L"Choose music..." : L"Music selected");
		wchar_t scenesLabel[64]{};
		swprintf_s(scenesLabel, L"%llu scenes selected", static_cast<unsigned long long>(g_videoScenes.size()));
		SetWindowTextW(g_imagesButton, scenesLabel);
		UpdateVideoButtons();
		EnableWindow(g_previewButton, !g_lastAudioPath.empty());
		UpdateCharacterCount();
		SaveSettings(owner);
		SetStatus(L"Project opened. Missing media or narration files may need to be reselected or generated.");
	}

	bool ChooseFfmpeg(HWND owner)
	{
		wchar_t fileName[MAX_PATH]{};
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"FFmpeg (ffmpeg.exe)\0ffmpeg.exe\0Executable files (*.exe)\0*.exe\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog))
		{
			return false;
		}
		g_ffmpegExecutable = fileName;
		SaveSettings(owner);
		SetWindowTextW(g_ffmpegButton, L"FFmpeg ready");
		UpdateVideoButtons();
		SetStatus(L"FFmpeg selected. Choose image/video scenes and create a video.");
		return true;
	}

	bool ChooseStockImages(HWND owner)
	{
		std::vector<wchar_t> selection(SceneSelectionBufferCharacters, L'\0');
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Images and videos (*.jpg;*.jpeg;*.png;*.webp;*.mp4;*.mov;*.mkv;*.webm;*.avi;*.m4v)\0*.jpg;*.jpeg;*.png;*.webp;*.mp4;*.mov;*.mkv;*.webm;*.avi;*.m4v\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = selection.data();
		dialog.nMaxFile = static_cast<DWORD>(selection.size());
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
		if (!GetOpenFileNameW(&dialog))
		{
			const DWORD dialogError = CommDlgExtendedError();
			if (dialogError == CommDlgBufferTooSmallError)
			{
				MessageBoxW(owner, L"The selected files exceed the file picker capacity. Select up to 1,000 scenes at a time.",
					L"Too many scenes selected", MB_OK | MB_ICONWARNING);
			}
			else if (dialogError != 0)
			{
				wchar_t errorCode[32]{};
				swprintf_s(errorCode, L"0x%08lX", static_cast<unsigned long>(dialogError));
				MessageBoxW(owner, (L"The scene file picker failed. Error: " + std::wstring(errorCode)).c_str(),
					L"Scene selection failed", MB_OK | MB_ICONERROR);
			}
			return false;
		}

		std::vector<std::wstring> paths;
		const wchar_t* first = selection.data();
		const wchar_t* next = first + wcslen(first) + 1;
		if (*next == L'\0')
		{
			paths.emplace_back(first);
		}
		else
		{
			const std::wstring directory(first);
			while (*next != L'\0')
			{
				paths.push_back(directory + L"\\" + next);
				next += wcslen(next) + 1;
			}
		}
		if (paths.size() > MaxVideoScenes)
		{
			MessageBoxW(owner, L"Audio Make supports up to 1,000 scenes per project. Select fewer scenes and try again.",
				L"Scene limit exceeded", MB_OK | MB_ICONINFORMATION);
			return false;
		}
		g_videoScenes.clear();
		g_sceneTimingWeights.clear();
		for (const auto& path : paths)
		{
			const size_t extensionPosition = path.find_last_of(L'.');
			const std::wstring extension = extensionPosition == std::wstring::npos
				? std::wstring() : path.substr(extensionPosition);
			const bool isVideo = _wcsicmp(extension.c_str(), L".mp4") == 0 || _wcsicmp(extension.c_str(), L".mov") == 0 ||
				_wcsicmp(extension.c_str(), L".mkv") == 0 || _wcsicmp(extension.c_str(), L".webm") == 0 ||
				_wcsicmp(extension.c_str(), L".avi") == 0 || _wcsicmp(extension.c_str(), L".m4v") == 0;
			g_videoScenes.push_back({ path, isVideo });
		}
		wchar_t label[64]{};
		swprintf_s(label, L"%llu scenes selected", static_cast<unsigned long long>(g_videoScenes.size()));
		SetWindowTextW(g_imagesButton, label);
		UpdateVideoButtons();
		SetStatus(L"Scenes are timed across the narration and crossfade; source clip audio is muted. Verify media licences before publishing.");
		return true;
	}

	void SetVideoFormat(HWND owner)
	{
		const int choice = MessageBoxW(owner,
			L"Choose output format:\n\nYes: YouTube landscape (1920 x 1080)\nNo: YouTube Shorts (1080 x 1920)\nCancel: more options (square)",
			L"Video format", MB_YESNOCANCEL | MB_ICONQUESTION);
		if (choice == IDYES) g_videoFormat = 0;
		else if (choice == IDNO) g_videoFormat = 1;
		else if (choice == IDCANCEL)
		{
			if (MessageBoxW(owner, L"Use square 1080 x 1080 output?", L"Square video format",
				MB_YESNO | MB_ICONQUESTION) != IDYES) return;
			g_videoFormat = 2;
		}
		else return;
		if (SaveSettings(owner))
		{
			const wchar_t* label = g_videoFormat == 0 ? L"YouTube landscape selected." :
				(g_videoFormat == 1 ? L"YouTube Shorts vertical format selected." : L"Square video format selected.");
			SetStatus(label);
		}
	}

	bool SetManualSceneTiming(HWND owner)
	{
		if (g_videoScenes.empty())
		{
			MessageBoxW(owner, L"Choose scenes before setting their timing.", L"No scenes selected", MB_OK | MB_ICONINFORMATION);
			return false;
		}
		wchar_t fileName[MAX_PATH]{};
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Scene timing text (*.txt)\0*.txt\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog)) return false;
		std::wifstream input(fileName);
		std::vector<double> weights;
		std::wstring line;
		while (std::getline(input, line))
		{
			if (line.find_first_not_of(L" \t\r") == std::wstring::npos) continue;
			wchar_t* end = nullptr;
			const double value = wcstod(line.c_str(), &end);
			if (end == line.c_str() || *end != L'\0' || !std::isfinite(value) || value <= 0.0 || value > 100000.0)
			{
				MessageBoxW(owner, L"Timing file must contain one positive number of seconds per scene, in scene order.",
					L"Invalid scene timing", MB_OK | MB_ICONERROR);
				return false;
			}
			weights.push_back(value);
		}
		if (!input.eof() || weights.size() != g_videoScenes.size())
		{
			MessageBoxW(owner, L"The timing file must contain exactly one positive duration for each selected scene.",
				L"Invalid scene timing", MB_OK | MB_ICONERROR);
			return false;
		}
		g_sceneTimingWeights = std::move(weights);
		SetStatus(L"Manual scene timing set. Durations are scaled proportionally to fit the narration.");
		return true;
	}

	struct TimelineEditorState
	{
		std::vector<VideoScene> originalScenes = g_videoScenes;
		std::vector<double> originalWeights = g_sceneTimingWeights;
		std::vector<AudioTrack> originalTracks = g_additionalAudioTracks;
		std::wstring originalBackground = g_backgroundAudioPath;
		std::wstring originalTitle = g_titleText;
		std::wstring originalCaptions = g_customCaptionPath;
		std::wstring originalTransition = g_videoTransition;
		bool originalTransitionsEnabled = g_videoTransitionsEnabled;
		int originalCaptionFontSize = g_captionFontSize;
		int originalCaptionMarginV = g_captionMarginV;
		int originalCaptionColor = g_captionColor;
		double originalMusicVolume = g_musicVolume;
		bool originalFadeMusic = g_fadeMusic;
	};

	bool ReadTimelineNumber(HWND dialog, int controlId, double minimum, double maximum, double& value)
	{
		wchar_t text[64]{};
		GetDlgItemTextW(dialog, controlId, text, ARRAYSIZE(text));
		wchar_t* end = nullptr;
		const double parsed = wcstod(text, &end);
		if (end == text || *end != L'\0' || !std::isfinite(parsed) || parsed < minimum || parsed > maximum)
			return false;
		value = parsed;
		return true;
	}

	bool ReadTimelineInteger(HWND dialog, int controlId, int minimum, int maximum, int& value)
	{
		wchar_t text[32]{};
		GetDlgItemTextW(dialog, controlId, text, ARRAYSIZE(text));
		wchar_t* end = nullptr;
		const long parsed = wcstol(text, &end, 10);
		if (end == text || *end != L'\0' || parsed < minimum || parsed > maximum)
			return false;
		value = static_cast<int>(parsed);
		return true;
	}

	void RefreshTimelineOverview(HWND dialog)
	{
		std::wostringstream overview;
		double narrationDuration = 0.0;
		const bool hasDuration = !g_lastAudioPath.empty() && ReadWaveDuration(g_lastAudioPath, narrationDuration);
		const bool useWeights = g_sceneTimingWeights.size() == g_videoScenes.size() &&
			std::all_of(g_sceneTimingWeights.begin(), g_sceneTimingWeights.end(),
				[](double weight) { return std::isfinite(weight) && weight > 0.0; });
		double totalWeight = 0.0;
		for (size_t i = 0; i < g_videoScenes.size(); ++i)
			totalWeight += useWeights ? g_sceneTimingWeights[i] : 1.0;
		if (g_videoScenes.empty())
			overview << L"No scenes selected. Add images or videos to see the visual track.";
		else
		{
			overview << L"VIDEO  ";
			for (size_t i = 0; i < g_videoScenes.size(); ++i)
			{
				const double weight = useWeights ? g_sceneTimingWeights[i] : 1.0;
				const double seconds = hasDuration ? narrationDuration * weight / totalWeight : weight;
				const int barLength = hasDuration ? (std::clamp)(static_cast<int>(seconds / narrationDuration * 24.0), 1, 24) : 1;
				const size_t slash = g_videoScenes[i].path.find_last_of(L"\\/");
				const std::wstring name = slash == std::wstring::npos ? g_videoScenes[i].path : g_videoScenes[i].path.substr(slash + 1);
				wchar_t durationText[32]{};
				if (hasDuration) swprintf_s(durationText, L"%02d:%04.1f", static_cast<int>(seconds / 60.0), std::fmod(seconds, 60.0));
				else swprintf_s(durationText, L"weight %.1f", seconds);
				overview << L"S" << (i + 1) << L"[" << std::wstring(static_cast<size_t>(barLength), L'#')
					<< L"] " << durationText << L" " << name << L" | ";
			}
			if (!hasDuration) overview << L"\r\nTiming is proportional by weight until narration is generated.";
		}
		overview << L"\r\nAUDIO  Narration (main)";
		if (!g_backgroundAudioPath.empty())
		{
			const size_t slash = g_backgroundAudioPath.find_last_of(L"\\/");
			overview << L" | Music: " << (slash == std::wstring::npos ? g_backgroundAudioPath : g_backgroundAudioPath.substr(slash + 1));
		}
		for (size_t i = 0; i < g_additionalAudioTracks.size(); ++i)
		{
			const std::wstring& path = g_additionalAudioTracks[i].path;
			const size_t slash = path.find_last_of(L"\\/");
			overview << L" | Track " << (i + 1) << L": " << (slash == std::wstring::npos ? path : path.substr(slash + 1));
		}
		SetDlgItemTextW(dialog, IDC_TIMELINE_OVERVIEW, overview.str().c_str());
	}

	void RefreshTimelineScenes(HWND dialog, int selection)
	{
		HWND list = GetDlgItem(dialog, IDC_TIMELINE_SCENE_LIST);
		SendMessageW(list, LB_RESETCONTENT, 0, 0);
		for (size_t i = 0; i < g_videoScenes.size(); ++i)
		{
			const VideoScene& scene = g_videoScenes[i];
			const size_t slash = scene.path.find_last_of(L"\\\\/");
			const std::wstring name = slash == std::wstring::npos ? scene.path : scene.path.substr(slash + 1);
			const double weight = i < g_sceneTimingWeights.size() ? g_sceneTimingWeights[i] : 1.0;
			const std::wstring entry = std::to_wstring(i + 1) + (scene.isVideo ? L"  VIDEO  " : L"  IMAGE  ") +
				name + L"  | weight " + std::to_wstring(weight).substr(0, 4);
			SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
		}
		if (!g_videoScenes.empty())
		{
			const int selected = (std::clamp)(selection, 0, static_cast<int>(g_videoScenes.size()) - 1);
			SendMessageW(list, LB_SETCURSEL, selected, 0);
			const VideoScene& scene = g_videoScenes[static_cast<size_t>(selected)];
			const double weight = static_cast<size_t>(selected) < g_sceneTimingWeights.size() ?
				g_sceneTimingWeights[static_cast<size_t>(selected)] : 1.0;
			SetDlgItemTextW(dialog, IDC_TIMELINE_SCENE_WEIGHT, std::to_wstring(weight).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_TRIM_START, std::to_wstring(scene.trimStartSeconds).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_TRIM_END, std::to_wstring(scene.trimEndSeconds).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_BRIGHTNESS, std::to_wstring(scene.brightness).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_ZOOM, std::to_wstring(scene.zoom).c_str());
		}
		else
		{
			SetDlgItemTextW(dialog, IDC_TIMELINE_SCENE_WEIGHT, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_TRIM_START, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_TRIM_END, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_BRIGHTNESS, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_ZOOM, L"");
		}
		RefreshTimelineOverview(dialog);
	}

	void RefreshTimelineTracks(HWND dialog, int selection)
	{
		HWND list = GetDlgItem(dialog, IDC_TIMELINE_AUDIO_LIST);
		SendMessageW(list, LB_RESETCONTENT, 0, 0);
		if (!g_backgroundAudioPath.empty())
		{
			const size_t slash = g_backgroundAudioPath.find_last_of(L"\\\\/");
			const std::wstring name = slash == std::wstring::npos ? g_backgroundAudioPath : g_backgroundAudioPath.substr(slash + 1);
			SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>((L"Music: " + name).c_str()));
		}
		for (size_t i = 0; i < g_additionalAudioTracks.size(); ++i)
		{
			const std::wstring& path = g_additionalAudioTracks[i].path;
			const size_t slash = path.find_last_of(L"\\\\/");
			const std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
			const std::wstring entry = L"Track " + std::to_wstring(i + 1) + L": " + name;
			SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
		}
		const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
		if (count > 0)
		{
			const int selected = (std::clamp)(selection, 0, count - 1);
			SendMessageW(list, LB_SETCURSEL, selected, 0);
			const bool isMainMusic = !g_backgroundAudioPath.empty() && selected == 0;
			const size_t index = static_cast<size_t>(selected - (isMainMusic ? 1 : 0));
			const AudioTrack defaults{};
			const AudioTrack& track = isMainMusic ? defaults : g_additionalAudioTracks[index];
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_VOLUME,
				std::to_wstring(isMainMusic ? g_musicVolume : track.volume).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_DELAY,
				std::to_wstring(isMainMusic ? 0.0 : track.delaySeconds).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_FADE_IN,
				std::to_wstring(isMainMusic ? (g_fadeMusic ? 1.0 : 0.0) : track.fadeInSeconds).c_str());
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_FADE_OUT,
				std::to_wstring(isMainMusic ? (g_fadeMusic ? 2.0 : 0.0) : track.fadeOutSeconds).c_str());
		}
		else
		{
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_VOLUME, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_DELAY, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_FADE_IN, L"");
			SetDlgItemTextW(dialog, IDC_TIMELINE_AUDIO_FADE_OUT, L"");
		}
		RefreshTimelineOverview(dialog);
	}

	INT_PTR CALLBACK TimelineEditorDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WM_INITDIALOG)
		{
			auto* state = reinterpret_cast<TimelineEditorState*>(lParam);
			SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(state));
			RefreshTimelineScenes(dialog, 0);
			RefreshTimelineTracks(dialog, 0);
			SetDlgItemTextW(dialog, IDC_TIMELINE_TITLE, g_titleText.c_str());
			SendDlgItemMessageW(dialog, IDC_TIMELINE_TITLE, EM_SETLIMITTEXT, 500, 0);
			HWND transitions = GetDlgItem(dialog, IDC_TIMELINE_TRANSITION);
			SendMessageW(transitions, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Crossfade"));
			SendMessageW(transitions, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Wipe left"));
			SendMessageW(transitions, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Smooth wipe left"));
			SendMessageW(transitions, CB_SETCURSEL, g_videoTransition == L"wipeleft" ? 1 : (g_videoTransition == L"smoothleft" ? 2 : 0), 0);
			CheckDlgButton(dialog, IDC_TIMELINE_TRANSITIONS_ENABLED,
				g_videoTransitionsEnabled ? BST_CHECKED : BST_UNCHECKED);
			HWND captionColor = GetDlgItem(dialog, IDC_TIMELINE_CAPTION_COLOR);
			SendMessageW(captionColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"White"));
			SendMessageW(captionColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Yellow"));
			SendMessageW(captionColor, CB_SETCURSEL, g_captionColor, 0);
			SetDlgItemInt(dialog, IDC_TIMELINE_CAPTION_SIZE, static_cast<UINT>(g_captionFontSize), FALSE);
			SetDlgItemInt(dialog, IDC_TIMELINE_CAPTION_MARGIN, static_cast<UINT>(g_captionMarginV), FALSE);
			SendDlgItemMessageW(dialog, IDC_TIMELINE_OVERVIEW, EM_SETLIMITTEXT, 200000, 0);
			RefreshTimelineOverview(dialog);
			return TRUE;
		}
		if (message != WM_COMMAND) return FALSE;
		const int control = LOWORD(wParam);
		if (control == IDCANCEL)
		{
			auto* state = reinterpret_cast<TimelineEditorState*>(GetWindowLongPtrW(dialog, DWLP_USER));
			g_videoScenes = state->originalScenes;
			g_sceneTimingWeights = state->originalWeights;
			g_additionalAudioTracks = state->originalTracks;
			g_backgroundAudioPath = state->originalBackground;
			g_titleText = state->originalTitle;
			g_customCaptionPath = state->originalCaptions;
			g_videoTransition = state->originalTransition;
			g_videoTransitionsEnabled = state->originalTransitionsEnabled;
			g_captionFontSize = state->originalCaptionFontSize;
			g_captionMarginV = state->originalCaptionMarginV;
			g_captionColor = state->originalCaptionColor;
			g_musicVolume = state->originalMusicVolume;
			g_fadeMusic = state->originalFadeMusic;
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		if (control == IDOK)
		{
			wchar_t title[501]{};
			GetDlgItemTextW(dialog, IDC_TIMELINE_TITLE, title, ARRAYSIZE(title));
			g_titleText = title;
			const int selection = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_TRANSITION, CB_GETCURSEL, 0, 0));
			int captionFontSize = 0;
			int captionMarginV = 0;
			if (!ReadTimelineInteger(dialog, IDC_TIMELINE_CAPTION_SIZE, 14, 72, captionFontSize) ||
				!ReadTimelineInteger(dialog, IDC_TIMELINE_CAPTION_MARGIN, 0, 400, captionMarginV))
			{
				MessageBoxW(dialog, L"Caption size must be 14-72 and bottom margin must be 0-400.",
					L"Invalid caption style", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			const int captionColor = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_CAPTION_COLOR, CB_GETCURSEL, 0, 0));
			if (captionColor < 0 || captionColor > 1)
			{
				MessageBoxW(dialog, L"Choose a caption color.", L"Invalid caption style", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			g_videoTransition = selection == 1 ? L"wipeleft" : (selection == 2 ? L"smoothleft" : L"fade");
			g_videoTransitionsEnabled = IsDlgButtonChecked(dialog, IDC_TIMELINE_TRANSITIONS_ENABLED) == BST_CHECKED;
			g_captionFontSize = captionFontSize;
			g_captionMarginV = captionMarginV;
			g_captionColor = captionColor;
			EndDialog(dialog, IDOK);
			return TRUE;
		}
		if (control == IDC_TIMELINE_SCENE_LIST && HIWORD(wParam) == LBN_SELCHANGE)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_SCENE_LIST, LB_GETCURSEL, 0, 0));
			RefreshTimelineScenes(dialog, selected);
			return TRUE;
		}
		if (control == IDC_TIMELINE_AUDIO_LIST && HIWORD(wParam) == LBN_SELCHANGE)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_AUDIO_LIST, LB_GETCURSEL, 0, 0));
			RefreshTimelineTracks(dialog, selected);
			return TRUE;
		}
		if (control == IDC_TIMELINE_MOVE_UP || control == IDC_TIMELINE_MOVE_DOWN)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_SCENE_LIST, LB_GETCURSEL, 0, 0));
			const int destination = selected + (control == IDC_TIMELINE_MOVE_UP ? -1 : 1);
			if (selected >= 0 && destination >= 0 && destination < static_cast<int>(g_videoScenes.size()))
			{
				if (g_sceneTimingWeights.size() != g_videoScenes.size()) g_sceneTimingWeights.assign(g_videoScenes.size(), 1.0);
				std::swap(g_videoScenes[static_cast<size_t>(selected)], g_videoScenes[static_cast<size_t>(destination)]);
				std::swap(g_sceneTimingWeights[static_cast<size_t>(selected)], g_sceneTimingWeights[static_cast<size_t>(destination)]);
				RefreshTimelineScenes(dialog, destination);
			}
			return TRUE;
		}
		if (control == IDC_TIMELINE_REMOVE_SCENE)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_SCENE_LIST, LB_GETCURSEL, 0, 0));
			if (selected >= 0)
			{
				g_videoScenes.erase(g_videoScenes.begin() + selected);
				if (g_sceneTimingWeights.size() == g_videoScenes.size() + 1)
					g_sceneTimingWeights.erase(g_sceneTimingWeights.begin() + selected);
				else g_sceneTimingWeights.clear();
				RefreshTimelineScenes(dialog, selected);
			}
			return TRUE;
		}
		if (control == IDC_TIMELINE_APPLY_SCENE)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_SCENE_LIST, LB_GETCURSEL, 0, 0));
			if (selected < 0) return TRUE;
			double weight = 0.0, trimStart = 0.0, trimEnd = 0.0, brightness = 0.0, zoom = 0.0;
			if (!ReadTimelineNumber(dialog, IDC_TIMELINE_SCENE_WEIGHT, 0.1, 100000.0, weight) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_TRIM_START, 0.0, 86400.0, trimStart) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_TRIM_END, 0.0, 86400.0, trimEnd) ||
				(trimEnd > 0.0 && trimEnd <= trimStart) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_BRIGHTNESS, -1.0, 1.0, brightness) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_ZOOM, 1.0, 2.0, zoom))
			{
				MessageBoxW(dialog, L"Enter a positive scene weight, valid trim in/out points (0 out means full clip), brightness from -1 to 1, and zoom from 1 to 2.",
					L"Invalid scene settings", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			if (g_sceneTimingWeights.size() != g_videoScenes.size()) g_sceneTimingWeights.assign(g_videoScenes.size(), 1.0);
			g_sceneTimingWeights[static_cast<size_t>(selected)] = weight;
			VideoScene& scene = g_videoScenes[static_cast<size_t>(selected)];
			scene.trimStartSeconds = trimStart;
			scene.trimEndSeconds = trimEnd;
			scene.brightness = brightness;
			scene.zoom = zoom;
			RefreshTimelineScenes(dialog, selected);
			return TRUE;
		}
		if (control == IDC_TIMELINE_ADD_AUDIO)
		{
			if (g_additionalAudioTracks.size() >= 3)
			{
				MessageBoxW(dialog, L"A project can have up to three additional audio tracks, plus the narration and music track.",
					L"Track limit reached", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			wchar_t path[MAX_PATH]{};
			OPENFILENAMEW picker{};
			picker.lStructSize = sizeof(picker);
			picker.hwndOwner = dialog;
			picker.lpstrFilter = L"Audio files (*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg;*.wma)\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg;*.wma\0All files (*.*)\0*.*\0\0";
			picker.lpstrFile = path;
			picker.nMaxFile = ARRAYSIZE(path);
			picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
			if (GetOpenFileNameW(&picker))
			{
				AudioTrack track;
				track.path = path;
				g_additionalAudioTracks.push_back(std::move(track));
				RefreshTimelineTracks(dialog, static_cast<int>(g_additionalAudioTracks.size()) - 1 + (!g_backgroundAudioPath.empty() ? 1 : 0));
			}
			return TRUE;
		}
		if (control == IDC_TIMELINE_REMOVE_AUDIO)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_AUDIO_LIST, LB_GETCURSEL, 0, 0));
			if (selected >= 0)
			{
				if (!g_backgroundAudioPath.empty() && selected == 0) g_backgroundAudioPath.clear();
				else
				{
					const size_t index = static_cast<size_t>(selected - (!g_backgroundAudioPath.empty() ? 1 : 0));
					if (index < g_additionalAudioTracks.size()) g_additionalAudioTracks.erase(g_additionalAudioTracks.begin() + index);
				}
				RefreshTimelineTracks(dialog, 0);
			}
			return TRUE;
		}
		if (control == IDC_TIMELINE_APPLY_AUDIO)
		{
			const int selected = static_cast<int>(SendDlgItemMessageW(dialog, IDC_TIMELINE_AUDIO_LIST, LB_GETCURSEL, 0, 0));
			if (selected < 0) return TRUE;
			double volume = 0.0, delay = 0.0, fadeIn = 0.0, fadeOut = 0.0;
			if (!ReadTimelineNumber(dialog, IDC_TIMELINE_AUDIO_VOLUME, 0.0, 1.0, volume) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_AUDIO_DELAY, 0.0, 3600.0, delay) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_AUDIO_FADE_IN, 0.0, 600.0, fadeIn) ||
				!ReadTimelineNumber(dialog, IDC_TIMELINE_AUDIO_FADE_OUT, 0.0, 600.0, fadeOut))
			{
				MessageBoxW(dialog, L"Enter volume from 0 to 1 and delay/fade durations from 0 to 600 seconds (delay up to 3600 seconds).",
					L"Invalid audio settings", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			if (!g_backgroundAudioPath.empty() && selected == 0)
			{
				g_musicVolume = volume;
				g_fadeMusic = fadeIn > 0.0 || fadeOut > 0.0;
			}
			else
			{
				const size_t index = static_cast<size_t>(selected - (!g_backgroundAudioPath.empty() ? 1 : 0));
				if (index < g_additionalAudioTracks.size())
				{
					AudioTrack& track = g_additionalAudioTracks[index];
					track.volume = volume;
					track.delaySeconds = delay;
					track.fadeInSeconds = fadeIn;
					track.fadeOutSeconds = fadeOut;
				}
			}
			RefreshTimelineTracks(dialog, selected);
			return TRUE;
		}
		if (control == IDC_TIMELINE_CAPTIONS)
		{
			if (!g_customCaptionPath.empty())
			{
				const int choice = MessageBoxW(dialog, L"Yes: open the selected SRT file in your text editor. No: choose a different caption file.",
					L"Custom captions", MB_YESNOCANCEL | MB_ICONQUESTION);
				if (choice == IDCANCEL) return TRUE;
				if (choice == IDYES)
				{
					if (reinterpret_cast<INT_PTR>(ShellExecuteW(dialog, L"open", g_customCaptionPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
						MessageBoxW(dialog, L"Windows could not open the selected captions file.", L"Caption editor unavailable", MB_OK | MB_ICONERROR);
					return TRUE;
				}
			}
			wchar_t path[MAX_PATH]{};
			OPENFILENAMEW picker{};
			picker.lStructSize = sizeof(picker);
			picker.hwndOwner = dialog;
			picker.lpstrFilter = L"SubRip captions (*.srt)\0*.srt\0All files (*.*)\0*.*\0\0";
			picker.lpstrFile = path;
			picker.nMaxFile = ARRAYSIZE(path);
			picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
			if (GetOpenFileNameW(&picker))
			{
				g_customCaptionPath = path;
				SetStatus(L"Custom captions selected; the chosen SRT will be used and copied beside the exported MP4.");
			}
			return TRUE;
		}
		if (control == IDC_TIMELINE_CLEAR_CAPTIONS)
		{
			g_customCaptionPath.clear();
			return TRUE;
		}
		return FALSE;
	}

	void EditTimeline(HWND owner)
	{
		TimelineEditorState state;
		if (DialogBoxParamW(g_instance, MAKEINTRESOURCEW(IDD_TIMELINE_EDITOR), owner,
			TimelineEditorDialogProc, reinterpret_cast<LPARAM>(&state)) == IDOK)
		{
			if (!g_backgroundAudioPath.empty()) SaveSettings(owner);
			wchar_t label[64]{};
			swprintf_s(label, L"%llu scenes selected", static_cast<unsigned long long>(g_videoScenes.size()));
			SetWindowTextW(g_imagesButton, label);
			UpdateVideoButtons();
			SetStatus(L"Storyboard edits are ready. Save the project to keep them for next time.");
		}
	}

	void PreviewSelectedVoice(HWND owner)
	{
		if (g_audioGenerationRunning || g_videoGenerationRunning)
		{
			MessageBoxW(owner, L"Wait until current generation finishes before previewing a voice.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const int selectedEngine = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		const bool useKinyarwanda = selectedEngine == static_cast<int>(KinyarwandaEngineSelection);
		const bool useKokoro = IsKokoroSelection(selectedEngine);
		const bool useOpenVino = useKokoro && SelectedKokoroUsesOpenVino();
		const int openVinoModel = useOpenVino ? SelectedKokoroOpenVinoModel() : 1;
		if (useKinyarwanda ? !KinyarwandaRuntimeReady() :
			(useKokoro ? !KokoroRuntimeReady(useOpenVino, openVinoModel) : (g_piperExecutable.empty() || g_voiceModelPath.empty())))
		{
			MessageBoxW(owner, L"Select and configure a speech engine before previewing a voice.",
				L"Voice unavailable", MB_OK | MB_ICONINFORMATION);
			return;
		}
		wchar_t temporaryFolder[MAX_PATH]{};
		const DWORD folderLength = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
		if (folderLength == 0 || folderLength >= ARRAYSIZE(temporaryFolder))
		{
			MessageBoxW(owner, L"The temporary folder could not be located for voice preview.",
				L"Preview unavailable", MB_OK | MB_ICONERROR);
			return;
		}
		PlaySoundW(nullptr, nullptr, 0);
		if (!g_voicePreviewPath.empty()) DeleteFileW(g_voicePreviewPath.c_str());
		g_voicePreviewPath = std::wstring(temporaryFolder) + L"AudioMake-voice-preview.wav";
		std::wstring failedStep;
		std::wstring errorDetail;
		SetStatus(L"Generating short voice preview...");
		const int rate = static_cast<int>(SendMessageW(g_rateSlider, TBM_GETPOS, 0, 0));
		HRESULT result = useKinyarwanda
			? RunKinyarwanda(owner, L"Muraho neza. Iyi ni ijwi rya Kinyarwanda.", g_voicePreviewPath, rate, failedStep, errorDetail)
			: (useKokoro
				? RunKokoro(owner, L"Hello! This is a preview of the selected voice.", g_voicePreviewPath,
					SelectedKokoroVoice(), rate, failedStep, errorDetail, false, useOpenVino, openVinoModel, false,
					L"af_sarah", L"am_michael", SelectedKokoroLanguageCode())
				: RunPiper(owner, g_piperExecutable, g_voiceModelPath,
					L"Hello! This is a preview of the selected voice.", g_voicePreviewPath, rate, failedStep, errorDetail));
		if (SUCCEEDED(result))
		{
			failedStep = L"Making the voice preview comfortably loud without clipping";
			result = NormalizeSpeechWav(g_voicePreviewPath);
		}
		if (FAILED(result))
		{
			std::wstring message = L"Voice preview failed. " + HResultMessage(result);
			if (!errorDetail.empty()) message += L"\n\n" + errorDetail;
			SetStatus(L"Voice preview failed.");
			MessageBoxW(owner, message.c_str(), L"Preview failed", MB_OK | MB_ICONERROR);
			return;
		}
		if (!PlaySoundW(g_voicePreviewPath.c_str(), nullptr, SND_FILENAME | SND_ASYNC))
		{
			MessageBoxW(owner, L"Windows could not play the voice preview WAV file.",
				L"Playback failed", MB_OK | MB_ICONERROR);
			return;
		}
		SetStatus(L"Playing a short preview of the selected voice.");
	}

	void InsertScriptTemplate(HWND owner, bool podcast)
	{
		const std::wstring currentScript = ReadCurrentScript();
		if (currentScript.find_first_not_of(L" \t\r\n") != std::wstring::npos &&
			MessageBoxW(owner, L"Replace the current script with this starter template? Save the current project first if you want to keep it.",
				L"Insert script template", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}
		const wchar_t* narrationTemplate =
			L"Chapter 1: Welcome\r\n\r\n"
			L"Welcome. Today, we are exploring an idea worth sharing.\r\n\r\n"
			L"First, let us look at the main question. What makes this topic useful in everyday life?\r\n\r\n"
			L"The key point is simple: clear examples help us understand the bigger picture.\r\n\r\n"
			L"Thanks for listening. Join me next time for another conversation.";
		const wchar_t* podcastTemplate =
			L"Host: Welcome, and thanks for joining us. Today we are talking about an idea worth sharing.\r\n\r\n"
			L"Guest: Thanks for having me. I am excited to explore the topic together.\r\n\r\n"
			L"Host: Let us start with the main question. Why does this matter in everyday life?\r\n"
			L"[pause: 1.0]\r\n"
			L"Guest: A useful way to think about it is to look at a simple example.\r\n\r\n"
			L"Host: That is a helpful perspective. What should listeners remember?\r\n"
			L"[pause: 0.7]\r\n"
			L"Guest: Start with one practical step, then build from there. Thanks for listening.";
		SetWindowTextW(g_editor, podcast ? podcastTemplate : narrationTemplate);
		g_editorDirty = true;
		g_podcastMode = podcast;
		SendMessageW(g_podcastModeCheck, BM_SETCHECK, podcast ? BST_CHECKED : BST_UNCHECKED, 0);
		UpdatePodcastControls();
		LayoutControls(owner);
		SaveAutosave();
		SaveSettings(owner);
		UpdateCharacterCount();
		SetFocus(g_editor);
		SetStatus(podcast
			? L"Podcast starter inserted. Edit the dialogue; [pause: 1.0] sets a one-second pause before the next speaker."
			: L"Narration starter inserted. Edit the script and chapter heading before generating.");
	}

	void InsertSongLyricsTemplate(HWND owner)
	{
		const std::wstring currentScript = ReadCurrentScript();
		if (currentScript.find_first_not_of(L" \t\r\n") != std::wstring::npos &&
			MessageBoxW(owner, L"Replace the current script with a song-lyrics starter? Save the current project first if you want to keep it.",
				L"Start a song draft", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}
		const wchar_t* lyricsTemplate =
			L"[Verse 1]\r\n"
			L"Write the opening image or idea here.\r\n"
			L"Add a second lyric line with a similar rhythm.\r\n\r\n"
			L"[Pre-Chorus]\r\n"
			L"Build anticipation before the main hook.\r\n\r\n"
			L"[Chorus]\r\n"
			L"Write the memorable central hook here.\r\n"
			L"Keep the strongest phrase easy to remember.\r\n\r\n"
			L"[Verse 2]\r\n"
			L"Develop the story with a new detail or point of view.\r\n\r\n"
			L"[Chorus]\r\n"
			L"Repeat or revise the chorus.\r\n\r\n"
			L"[Bridge]\r\n"
			L"Introduce a contrast, reveal, or emotional turn.\r\n\r\n"
			L"[Final Chorus]\r\n"
			L"Bring the hook back for the ending.\r\n\r\n"
			L"[Outro]\r\n"
			L"Close with one final image or line.";
		SetWindowTextW(g_editor, lyricsTemplate);
		g_editorDirty = true;
		g_podcastMode = false;
		SendMessageW(g_podcastModeCheck, BM_SETCHECK, BST_UNCHECKED, 0);
		UpdatePodcastControls();
		LayoutControls(owner);
		SaveAutosave();
		SaveSettings(owner);
		UpdateCharacterCount();
		SetFocus(g_editor);
		SetStatus(L"Song draft inserted. Section labels are excluded from the spoken WAV demo; current voices do not sing.");
	}

	void ExportLyrics(HWND owner)
	{
		const std::wstring lyrics = ReadCurrentScript();
		if (lyrics.find_first_not_of(L" \t\r\n") == std::wstring::npos)
		{
			MessageBoxW(owner, L"Write or open a lyrics draft before exporting.", L"No lyrics to export", MB_OK | MB_ICONINFORMATION);
			return;
		}
		wchar_t path[MAX_PATH] = L"song-lyrics.txt";
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Lyrics text (*.txt)\0*.txt\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = path;
		dialog.nMaxFile = ARRAYSIZE(path);
		dialog.lpstrDefExt = L"txt";
		dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetSaveFileNameW(&dialog)) return;
		const std::string utf8Lyrics = ToUtf8(lyrics);
		if (utf8Lyrics.empty())
		{
			MessageBoxW(owner, L"The lyrics could not be encoded as UTF-8.", L"Lyrics export failed", MB_OK | MB_ICONERROR);
			return;
		}
		HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			const std::wstring detail = L"Could not create the lyrics file.\n\n" + HResultMessage(error);
			MessageBoxW(owner, detail.c_str(), L"Lyrics export failed", MB_OK | MB_ICONERROR);
			return;
		}
		const BYTE utf8Bom[] = { 0xEF, 0xBB, 0xBF };
		DWORD written = 0;
		DWORD writeError = ERROR_SUCCESS;
		if (!WriteFile(file, utf8Bom, sizeof(utf8Bom), &written, nullptr)) writeError = GetLastError();
		else if (written != sizeof(utf8Bom)) writeError = ERROR_WRITE_FAULT;
		if (writeError == ERROR_SUCCESS)
		{
			if (!WriteFile(file, utf8Lyrics.data(), static_cast<DWORD>(utf8Lyrics.size()), &written, nullptr)) writeError = GetLastError();
			else if (written != static_cast<DWORD>(utf8Lyrics.size())) writeError = ERROR_WRITE_FAULT;
		}
		const BOOL closed = CloseHandle(file);
		const DWORD closeError = closed ? ERROR_SUCCESS : GetLastError();
		if (writeError != ERROR_SUCCESS || !closed)
		{
			const HRESULT error = HRESULT_FROM_WIN32(writeError != ERROR_SUCCESS ? writeError : closeError);
			const std::wstring detail = L"Could not finish writing the lyrics file.\n\n" + HResultMessage(error);
			MessageBoxW(owner, detail.c_str(), L"Lyrics export failed", MB_OK | MB_ICONERROR);
			return;
		}
		SetStatus(L"Lyrics exported as UTF-8 text.");
	}

	struct SongGenerationOptions
	{
		std::wstring description;
		int durationSeconds = 180;
	};

	INT_PTR CALLBACK SongOptionsDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WM_INITDIALOG)
		{
			auto* options = reinterpret_cast<SongGenerationOptions*>(lParam);
			SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(options));
			SetDlgItemTextW(dialog, IDC_SONG_DESCRIPTION,
				options->description.empty() ? L"Melodic pop, expressive lead vocals, warm piano, modern drums, uplifting chorus" : options->description.c_str());
			SetDlgItemTextW(dialog, IDC_SONG_DURATION, std::to_wstring(options->durationSeconds).c_str());
			return TRUE;
		}
		if (message != WM_COMMAND) return FALSE;
		if (LOWORD(wParam) == IDCANCEL)
		{
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		if (LOWORD(wParam) == IDOK)
		{
			auto* options = reinterpret_cast<SongGenerationOptions*>(GetWindowLongPtrW(dialog, DWLP_USER));
			wchar_t description[2049]{};
			wchar_t durationText[32]{};
			GetDlgItemTextW(dialog, IDC_SONG_DESCRIPTION, description, ARRAYSIZE(description));
			GetDlgItemTextW(dialog, IDC_SONG_DURATION, durationText, ARRAYSIZE(durationText));
			wchar_t* end = nullptr;
			const long duration = wcstol(durationText, &end, 10);
			if (description[0] == L'\0' || wcsnlen_s(description, ARRAYSIZE(description)) > 1500)
			{
				MessageBoxW(dialog, L"Enter a sound description of 1 to 1,500 characters.", L"Song description needed", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			if (end == durationText || *end != L'\0' || duration < 10 || duration > 600)
			{
				MessageBoxW(dialog, L"Choose a whole-number duration from 10 to 600 seconds.", L"Duration out of range", MB_OK | MB_ICONINFORMATION);
				return TRUE;
			}
			options->description = description;
			options->durationSeconds = static_cast<int>(duration);
			EndDialog(dialog, IDOK);
			return TRUE;
		}
		return FALSE;
	}

	void ConfigureSingingEngine(HWND owner)
	{
		wchar_t executable[MAX_PATH]{};
		if (!g_singingEngineExecutable.empty())
			wcscpy_s(executable, ARRAYSIZE(executable), g_singingEngineExecutable.c_str());
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"ACE Music command (acemusic.exe)\0acemusic.exe\0Applications (*.exe)\0*.exe\0\0";
		dialog.lpstrFile = executable;
		dialog.nMaxFile = ARRAYSIZE(executable);
		dialog.lpstrTitle = L"Select the ACE Music command-line executable";
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog)) return;
		g_singingEngineExecutable = executable;
		if (!SaveSettings(owner)) return;
		UpdateToolsStatus();
		SetStatus(L"ACE Music command selected. Use Create → Generate sung song from lyrics.");
	}

	void DownloadSingingEngine(HWND owner)
	{
		if (MessageBoxW(owner,
			L"Open the official ACE Music V1 Flash download page? The engine is installed separately from Audio Make. Its first setup may need about 13 GB of disk space and model downloads; GPU compatibility and requirements vary by computer. After installing, select the acemusic.exe command in Help.",
			L"Set up sung-song generation", MB_YESNO | MB_ICONINFORMATION) != IDYES)
		{
			return;
		}
		if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open",
			L"https://github.com/ACE-Music/ACE-Music-V1-Flash/releases/latest", nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
		{
			MessageBoxW(owner, L"Could not open the official ACE Music releases page.", L"Singing engine setup", MB_OK | MB_ICONERROR);
			return;
		}
		SetStatus(L"Opened the official ACE Music V1 Flash download page.");
	}

	void ApplySpeakingPreset(HWND owner, int rate)
	{
		SendMessageW(g_rateSlider, TBM_SETPOS, TRUE, rate);
		SendMessageW(owner, WM_HSCROLL, 0, reinterpret_cast<LPARAM>(g_rateSlider));
		SetStatus(rate < 0 ? L"Slow and clear preset selected (10% slower)." :
			(rate > 0 ? L"Brisk preset selected (10% faster)." : L"Natural speaking-rate preset selected."));
	}

	void ConfigureAudioFinishing(HWND owner)
	{
		const int normalizeChoice = MessageBoxW(owner,
			L"Normalize narration loudness for video exports?\nYes: normalize narration and duck background music under speech.\nNo: mix audio without normalization or ducking.",
			L"Audio finishing", MB_YESNO | MB_ICONQUESTION);
		if (normalizeChoice != IDYES && normalizeChoice != IDNO) return;
		g_normalizeAudio = normalizeChoice == IDYES;
		const int musicChoice = MessageBoxW(owner,
			L"Choose background music level:\nYes: subtle (6%).\nNo: balanced (15%).\nCancel: keep the current level.",
			L"Background music level", MB_YESNOCANCEL | MB_ICONQUESTION);
		if (musicChoice == IDYES) g_musicVolume = 0.06;
		else if (musicChoice == IDNO) g_musicVolume = 0.15;
		const int fadeChoice = MessageBoxW(owner, L"Fade background music in at the start and out at the end of each video?",
			L"Music fades", MB_YESNO | MB_ICONQUESTION);
		g_fadeMusic = fadeChoice == IDYES;
		if (!SaveSettings(owner)) return;
		SetStatus(g_normalizeAudio ? L"Narration normalization and speech-aware music ducking enabled." :
			L"Audio normalization and ducking disabled; music level saved for exports.");
	}

	void EditLastCaptions(HWND owner)
	{
		if (g_lastVideoPath.empty())
		{
			MessageBoxW(owner, L"Export a video first to create its speech-timed caption file.",
				L"No captions yet", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const std::wstring captionPath = g_lastVideoPath + L".srt";
		if (!FileMeetsMinimumSize(captionPath, 20) ||
			reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", captionPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
		{
			MessageBoxW(owner, L"The caption file could not be opened.", L"Caption editor unavailable", MB_OK | MB_ICONERROR);
		}
	}

	bool ChooseBackgroundAudio(HWND owner)
	{
		if (!g_backgroundAudioPath.empty())
		{
			const int choice = MessageBoxW(owner,
				L"Yes: choose or replace background music.\nNo: remove the selected music.\nCancel: keep the current selection.",
				L"Background music", MB_YESNOCANCEL | MB_ICONQUESTION);
			if (choice == IDNO)
			{
				g_backgroundAudioPath.clear();
				if (!SaveSettings(owner)) return false;
				SetWindowTextW(g_backgroundAudioButton, L"Choose music...");
				SetStatus(L"Background music removed.");
				return true;
			}
			if (choice != IDYES) return false;
		}

		wchar_t fileName[MAX_PATH]{};
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"Audio files (*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg)\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.ogg\0All files (*.*)\0*.*\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetOpenFileNameW(&dialog)) return false;
		g_backgroundAudioPath = fileName;
		if (!SaveSettings(owner)) return false;
		SetWindowTextW(g_backgroundAudioButton, L"Music selected");
		const int volumePercent = static_cast<int>(g_musicVolume * 100.0);
		SetStatus((L"Background music will be mixed at " + std::to_wstring(volumePercent) + L"% volume under narration.").c_str());
		return true;
	}

	bool ReadWaveDuration(const std::wstring& path, double& duration)
	{
		std::ifstream input(path, std::ios::binary);
		char header[12]{};
		if (!input.read(header, sizeof(header)) || std::string(header, 4) != "RIFF" ||
			std::string(header + 8, 4) != "WAVE")
		{
			return false;
		}

		DWORD byteRate = 0;
		DWORD dataSize = 0;
		while (input)
		{
			char chunkHeader[8]{};
			if (!input.read(chunkHeader, sizeof(chunkHeader)))
			{
				break;
			}
			DWORD chunkSize = 0;
			memcpy(&chunkSize, chunkHeader + 4, sizeof(chunkSize));
			const std::string chunkName(chunkHeader, 4);
			if (chunkName == "fmt " && chunkSize >= 16)
			{
				char format[16]{};
				if (!input.read(format, sizeof(format)))
				{
					return false;
				}
				memcpy(&byteRate, format + 8, sizeof(byteRate));
				input.seekg(static_cast<std::streamoff>(chunkSize - sizeof(format)), std::ios::cur);
			}
			else if (chunkName == "data")
			{
				dataSize = chunkSize;
				break;
			}
			else
			{
				input.seekg(static_cast<std::streamoff>(chunkSize), std::ios::cur);
			}
			if ((chunkSize & 1U) != 0)
			{
				input.seekg(1, std::ios::cur);
			}
		}
		if (byteRate == 0 || dataSize == 0)
		{
			return false;
		}
		duration = static_cast<double>(dataSize) / byteRate;
		return duration > 0.0;
	}

	std::wstring EscapeFilterPath(const std::wstring& path)
	{
		std::wstring escaped;
		for (wchar_t character : path)
		{
			if (character == L'\\')
			{
				escaped += L'/';
			}
			else if (character == L':')
			{
				escaped += L"\\:";
			}
			else if (character == L'\'')
			{
				escaped += L"\\'";
			}
			else
			{
				escaped += character;
			}
		}
		return escaped;
	}

	std::wstring FormatRemainingTime(double seconds)
	{
		const unsigned long long totalSeconds = static_cast<unsigned long long>((std::max)(0.0, seconds));
		const unsigned long long hours = totalSeconds / 3600;
		const unsigned long long minutes = (totalSeconds / 60) % 60;
		const unsigned long long remainingSeconds = totalSeconds % 60;
		wchar_t formatted[32]{};
		if (hours > 0)
			swprintf_s(formatted, L"%llu:%02llu:%02llu", hours, minutes, remainingSeconds);
		else
			swprintf_s(formatted, L"%02llu:%02llu", minutes, remainingSeconds);
		return formatted;
	}

	bool ReadFfmpegProgress(const std::wstring& path, long long& renderedMicroseconds)
	{
		HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		const DWORD size = GetFileSize(file, nullptr);
		if (size == INVALID_FILE_SIZE || size == 0 || size > 65536)
		{
			CloseHandle(file);
			return false;
		}
		std::string contents(size, '\0');
		DWORD bytesRead = 0;
		const BOOL read = ReadFile(file, contents.data(), size, &bytesRead, nullptr);
		CloseHandle(file);
		if (!read || bytesRead == 0) return false;
		contents.resize(bytesRead);
		const std::string key = "out_time_us=";
		const size_t position = contents.rfind(key);
		if (position == std::string::npos) return false;
		const char* value = contents.c_str() + position + key.size();
		char* end = nullptr;
		const long long parsed = _strtoi64(value, &end, 10);
		if (end == value || (*end != '\r' && *end != '\n') || parsed < 0) return false;
		renderedMicroseconds = parsed;
		return true;
	}

	void PostVideoStatus(HWND owner, const std::wstring& message)
	{
		std::unique_ptr<std::wstring> status(new (std::nothrow) std::wstring(message));
		if (status && PostMessageW(owner, VideoProgressMessage, 0, reinterpret_cast<LPARAM>(status.get())))
			status.release();
	}

	void PostVideoProgress(HWND owner, const std::wstring& encoder, unsigned int percent,
		const std::wstring& remaining, const std::wstring& elapsed)
	{
		PostVideoStatus(owner, L"Stage 2/3: " + encoder + L" | Render " + std::to_wstring(percent) +
			L"% | elapsed " + elapsed + L" | approx. " + remaining + L" remaining");
	}

	HRESULT RunWhisperAlignment(HWND owner, const std::wstring& wavPath, const std::wstring& captionPath,
		std::wstring& errorMessage, ULONGLONG& elapsedMilliseconds)
	{
		elapsedMilliseconds = 0;
		const std::wstring folder = GetWhisperDirectory();
		std::wstring executable;
		const std::wstring modelPath = folder + L"\\ggml-small.en.bin";
		if (folder.empty() || !FindNamedFile(folder, L"whisper-cli.exe", executable) ||
			!FileMeetsMinimumSize(modelPath, 450ULL * 1024 * 1024))
		{
			errorMessage = L"Install the offline Whisper speech-alignment runtime from Help before exporting a video.";
			return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		}
		std::wstring outputBase = captionPath;
		if (outputBase.size() >= 4 && _wcsicmp(outputBase.c_str() + outputBase.size() - 4, L".srt") == 0)
		{
			outputBase.resize(outputBase.size() - 4);
		}
		DeleteFileW(captionPath.c_str());
		const std::wstring logPath = captionPath + L".whisper.log";
		SYSTEM_INFO systemInfo{};
		GetSystemInfo(&systemInfo);
		const DWORD threadCount = (std::min)(static_cast<DWORD>(12),
			(std::max)(static_cast<DWORD>(2), systemInfo.dwNumberOfProcessors));
		const std::wstring commandLine = QuoteWindowsArgument(executable) + L" -m " + QuoteWindowsArgument(modelPath) +
			L" -f " + QuoteWindowsArgument(wavPath) + L" -osrt -of " + QuoteWindowsArgument(outputBase) +
			L" -l en -t " + std::to_wstring(threadCount) + L" -np";
			std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
			mutableCommand.push_back(L'\0');
			SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE nullOutput = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
			&security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (nullOutput == INVALID_HANDLE_VALUE || errorLog == INVALID_HANDLE_VALUE)
		{
			const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
			if (nullOutput != INVALID_HANDLE_VALUE) CloseHandle(nullOutput);
			if (errorLog != INVALID_HANDLE_VALUE) CloseHandle(errorLog);
			errorMessage = L"Could not prepare Whisper output handles: " + HResultMessage(result);
			return result;
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		startup.hStdOutput = nullOutput;
		startup.hStdError = errorLog;
		PROCESS_INFORMATION process{};
		PostVideoStatus(owner, L"Stage 1/3: Starting Whisper caption alignment...");
		const BOOL created = StartProcess(executable.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS,
			folder.c_str(), &startup, &process);
		CloseHandle(nullOutput);
		CloseHandle(errorLog);
		if (!created)
		{
			const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
			DeleteFileW(logPath.c_str());
			errorMessage = L"Could not start Whisper: " + HResultMessage(result);
			return result;
		}
		const ULONGLONG stageStart = GetTickCount64();
		PostVideoStatus(owner, L"Stage 1/3: Whisper captions | elapsed 00:00");
		ULONGLONG lastStageUpdate = stageStart;
		DWORD waitResult = WAIT_TIMEOUT;
		while ((waitResult = WaitForSingleObject(process.hProcess, 1000)) == WAIT_TIMEOUT)
		{
			const ULONGLONG now = GetTickCount64();
			if (now - lastStageUpdate >= 1000)
			{
				PostVideoStatus(owner, L"Stage 1/3: Whisper captions | elapsed " +
					FormatRemainingTime(static_cast<double>(now - stageStart) / 1000.0));
				lastStageUpdate = now;
			}
		}
		DWORD exitCode = 0;
		HRESULT result = waitResult == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exitCode)
			? (exitCode == 0 ? S_OK : HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED))
			: HRESULT_FROM_WIN32(GetLastError());
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (SUCCEEDED(result) && !FileMeetsMinimumSize(captionPath, 20))
		{
			result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		if (FAILED(result))
		{
			errorMessage = L"Whisper could not generate speech-timed captions. " + HResultMessage(result);
			const std::wstring details = ReadUtf8File(logPath);
			if (!details.empty())
			{
				errorMessage += L"\n\n" + details.substr(details.size() > 6000 ? details.size() - 6000 : 0);
			}
			DeleteFileW(captionPath.c_str());
		}
		DeleteFileW(logPath.c_str());
		elapsedMilliseconds = GetTickCount64() - stageStart;
		if (SUCCEEDED(result))
		{
			PostVideoStatus(owner, L"Stage 1/3: Whisper captions complete in " +
				FormatRemainingTime(static_cast<double>(elapsedMilliseconds) / 1000.0));
		}
		return result;
	}

	struct TemporarySceneStaging
	{
		std::wstring directory;
		std::vector<std::wstring> files;

		~TemporarySceneStaging()
		{
			for (const auto& file : files) DeleteFileW(file.c_str());
			if (!directory.empty()) RemoveDirectoryW(directory.c_str());
		}

		bool Create(const std::vector<VideoScene>& scenes, std::vector<VideoScene>& stagedScenes, std::wstring& error)
		{
			wchar_t temporaryFolder[MAX_PATH]{};
			const DWORD folderLength = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
			if (folderLength == 0 || folderLength >= ARRAYSIZE(temporaryFolder))
			{
				error = L"Windows could not locate a temporary folder for shortening scene paths.";
				return false;
			}
			wchar_t temporaryName[MAX_PATH]{};
			if (!GetTempFileNameW(temporaryFolder, L"AMV", 0, temporaryName))
			{
				error = L"Windows could not reserve a temporary scene folder: " + HResultMessage(HRESULT_FROM_WIN32(GetLastError()));
				return false;
			}
			if (!DeleteFileW(temporaryName) || !CreateDirectoryW(temporaryName, nullptr))
			{
				const DWORD failure = GetLastError();
				DeleteFileW(temporaryName);
				error = L"Windows could not create a temporary scene folder: " + HResultMessage(HRESULT_FROM_WIN32(failure));
				return false;
			}
			directory = temporaryName;
			stagedScenes.clear();
			stagedScenes.reserve(scenes.size());
			files.reserve(scenes.size());
			for (size_t i = 0; i < scenes.size(); ++i)
			{
				const DWORD attributes = GetFileAttributesW(scenes[i].path.c_str());
				if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				{
					error = L"A selected scene file is missing or is not a file: " + scenes[i].path;
					return false;
				}
				const size_t slash = scenes[i].path.find_last_of(L"\\/");
				const size_t dot = scenes[i].path.find_last_of(L'.');
				const std::wstring extension = dot != std::wstring::npos &&
					(slash == std::wstring::npos || dot > slash) ? scenes[i].path.substr(dot) : L"";
				wchar_t numberedName[16]{};
				swprintf_s(numberedName, L"\\s%04zu", i + 1);
				const std::wstring stagedPath = directory + numberedName + extension;
				if (!CreateHardLinkW(stagedPath.c_str(), scenes[i].path.c_str(), nullptr) &&
					!CopyFileW(scenes[i].path.c_str(), stagedPath.c_str(), TRUE))
				{
					error = L"A scene could not be staged in the temporary folder: " + scenes[i].path +
					L"\n\n" + HResultMessage(HRESULT_FROM_WIN32(GetLastError()));
					return false;
				}
				files.push_back(stagedPath);
				stagedScenes.push_back(scenes[i]);
				stagedScenes.back().path = stagedPath;
			}
			return true;
		}
	};

	constexpr size_t ScenesPerBatch = 20;

	// Keeps Windows from sleeping while this thread is generating.
	struct StayAwake
	{
		StayAwake() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }
		~StayAwake() { SetThreadExecutionState(ES_CONTINUOUS); }
	};

	// The last few kilobytes of a log, where FFmpeg reports what went wrong.
	std::wstring ReadLogTail(HANDLE file)
	{
		LARGE_INTEGER size{};
		if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) return L"";
		const DWORD amount = static_cast<DWORD>((std::min)(size.QuadPart, static_cast<LONGLONG>(4096)));
		LARGE_INTEGER offset{};
		offset.QuadPart = size.QuadPart - amount;
		std::vector<char> bytes(amount);
		DWORD bytesRead = 0;
		if (!SetFilePointerEx(file, offset, nullptr, FILE_BEGIN) ||
			!ReadFile(file, bytes.data(), amount, &bytesRead, nullptr) || bytesRead == 0) return L"";
		const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytesRead), nullptr, 0);
		if (length <= 0) return L"";
		std::wstring text(static_cast<size_t>(length), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytesRead), text.data(), length);
		return text;
	}

	HRESULT RunFfmpegCommand(const std::wstring& command, const std::wstring& workingDirectory,
		const std::wstring& logPath, std::wstring& processError)
	{
		if (command.size() >= 32767)
		{
			processError = L"The FFmpeg command is too long. Use shorter folder and file names.";
			return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
		}
		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE log = CreateFileW(logPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, &security,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (log == INVALID_HANDLE_VALUE)
		{
			processError = L"Could not create the FFmpeg log file.";
			return HRESULT_FROM_WIN32(GetLastError());
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdOutput = log;
		startup.hStdError = log;
		PROCESS_INFORMATION process{};
		std::vector<wchar_t> mutableCommand(command.begin(), command.end());
		mutableCommand.push_back(L'\0');
		if (!StartProcess(nullptr, mutableCommand.data(), TRUE, CREATE_NO_WINDOW,
			workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup, &process))
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(log);
			processError = L"Could not start FFmpeg.";
			return error;
		}
		DWORD exitCode = 1;
		const bool finished = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
			GetExitCodeProcess(process.hProcess, &exitCode);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		const HRESULT result = finished && exitCode == 0 ? S_OK : HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
		if (FAILED(result)) processError = ReadLogTail(log);
		CloseHandle(log);
		return result;
	}

	HRESULT CreateYouTubeVideo(HWND owner, const std::wstring& ffmpegExecutable, const std::wstring& wavPath,
		const std::wstring& narration, const std::vector<VideoScene>& scenes, const std::vector<double>& sceneTimingWeights,
		const std::wstring& backgroundAudioPath, const std::vector<AudioTrack>& additionalAudioTracks,
		const std::wstring& titleText, const std::wstring& customCaptionPath, const std::wstring& transition,
		bool transitionsEnabled, int captionFontSize, int captionMarginV, int captionColor,
		const std::wstring& outputPath, int videoFormat,
		double musicVolume, bool normalizeAudio, bool fadeMusic, bool preferHardwareEncoder, double previewSeconds,
		bool forceCaptionAlignment, std::wstring& errorMessage, bool& usedHardwareEncoder, bool& usedCpuFallback,
		bool& whisperWasSkipped, ULONGLONG& whisperElapsedMilliseconds, ULONGLONG& renderElapsedMilliseconds)
	{
		usedHardwareEncoder = false;
		usedCpuFallback = false;
		whisperWasSkipped = false;
		whisperElapsedMilliseconds = 0;
		renderElapsedMilliseconds = 0;
		if (ffmpegExecutable.empty() || GetFileAttributesW(ffmpegExecutable.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			errorMessage = L"Select a valid ffmpeg.exe first.";
			return E_INVALIDARG;
		}
		if (scenes.empty())
		{
			errorMessage = L"Select one or more image or video scenes first.";
			return E_INVALIDARG;
		}
		if (!backgroundAudioPath.empty() && GetFileAttributesW(backgroundAudioPath.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			errorMessage = L"The selected background music file could not be found.";
			return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		}

		double audioDuration = 0.0;
		if (!ReadWaveDuration(wavPath, audioDuration))
		{
			errorMessage = L"Could not read the duration from the generated WAV file.";
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		const double renderDuration = previewSeconds > 0.0 ? (std::min)(audioDuration, previewSeconds) : audioDuration;
		const bool useCustomCaptions = !customCaptionPath.empty();
		const std::wstring captionPath = useCustomCaptions ? customCaptionPath : outputPath + L".srt";
		if (useCustomCaptions && !FileMeetsMinimumSize(captionPath, 20))
		{
			errorMessage = L"The selected custom caption file is missing or empty: " + captionPath;
			return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		}
		// Timings saved during speech generation use the script's own words, so Whisper is not needed.
		// Captions edited after that are newer and are kept.
		const bool scriptCaptions = !useCustomCaptions && HasScriptCaptions(wavPath, audioDuration);
		if (scriptCaptions && (forceCaptionAlignment || !FileMeetsMinimumSize(captionPath, 20) ||
			IsOlderThan(captionPath, CaptionTimingsPath(wavPath))))
		{
			if (!CopyFileW(CaptionTimingsPath(wavPath).c_str(), captionPath.c_str(), FALSE))
			{
				errorMessage = L"Could not write the caption file: " + captionPath;
				return HRESULT_FROM_WIN32(GetLastError());
			}
			whisperWasSkipped = true;
			PostVideoStatus(owner, L"Stage 1/3: Captions taken from your script.");
		}
		else if (!useCustomCaptions && !scriptCaptions && (forceCaptionAlignment || !FileMeetsMinimumSize(captionPath, 20)))
		{
			const HRESULT alignmentResult = RunWhisperAlignment(owner, wavPath, captionPath, errorMessage,
				whisperElapsedMilliseconds);
			if (FAILED(alignmentResult))
			{
				return alignmentResult;
			}
		}
		else
		{
			whisperWasSkipped = true;
			PostVideoStatus(owner, L"Stage 1/3: Captions already available; skipping Whisper (0:00).");
		}
		const ULONGLONG renderStageStart = GetTickCount64();
		PostVideoStatus(owner, L"Stage 2/3: Preparing video render...");

		const int frameWidth = videoFormat == 1 ? 1080 : (videoFormat == 2 ? 1080 : 1920);
		const int frameHeight = videoFormat == 1 ? 1920 : (videoFormat == 2 ? 1080 : 1080);
		std::vector<AudioTrack> audioTracks;
		if (!backgroundAudioPath.empty())
		{
			AudioTrack musicTrack;
			musicTrack.path = backgroundAudioPath;
			musicTrack.volume = musicVolume;
			musicTrack.fadeInSeconds = fadeMusic ? 1.0 : 0.0;
			musicTrack.fadeOutSeconds = fadeMusic ? 2.0 : 0.0;
			audioTracks.push_back(std::move(musicTrack));
		}
		for (const auto& track : additionalAudioTracks)
		{
			if (GetFileAttributesW(track.path.c_str()) == INVALID_FILE_ATTRIBUTES)
			{
				errorMessage = L"An added audio track is missing: " + track.path;
				return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
			}
			audioTracks.push_back(track);
		}
		const size_t firstSceneInput = audioTracks.size() + 1;
		const double transitionDuration = transitionsEnabled && scenes.size() > 1
			? (std::min)(0.6, renderDuration / (2.0 * static_cast<double>(scenes.size()))) : 0.0;
		const bool useManualSceneTiming = sceneTimingWeights.size() == scenes.size() &&
			std::all_of(sceneTimingWeights.begin(), sceneTimingWeights.end(),
				[](double weight) { return std::isfinite(weight) && weight > 0.0; });
		std::vector<double> sceneWeights(scenes.size(), 0.0);
		if (useManualSceneTiming)
		{
			sceneWeights = sceneTimingWeights;
		}
		std::vector<double> sentenceWeights;
		double sentenceWeight = 0.0;
		if (!useManualSceneTiming)
		for (wchar_t character : narration)
		{
			if (character == L'.' || character == L'!' || character == L'?' || character == static_cast<wchar_t>(0x3002))
			{
				if (sentenceWeight > 0.0)
				{
					sentenceWeights.push_back(sentenceWeight);
					sentenceWeight = 0.0;
				}
			}
			else if (!iswspace(character))
			{
				sentenceWeight += 1.0;
			}
		}
		if (sentenceWeight > 0.0)
		{
			sentenceWeights.push_back(sentenceWeight);
		}
		if (!useManualSceneTiming)
		{
			for (size_t i = 0; i < sentenceWeights.size(); ++i)
			{
				const size_t sceneIndex = (std::min)(scenes.size() - 1, i * scenes.size() / sentenceWeights.size());
				sceneWeights[sceneIndex] += sentenceWeights[i];
			}
		}
		if (!useManualSceneTiming && sentenceWeights.size() < scenes.size())
		{
			const double averageWeight = sentenceWeights.empty()
				? 1.0 : std::accumulate(sentenceWeights.begin(), sentenceWeights.end(), 0.0) / scenes.size();
			std::fill(sceneWeights.begin(), sceneWeights.end(), averageWeight);
		}
		else if (!useManualSceneTiming)
		{
			for (double& weight : sceneWeights)
			{
				weight = (std::max)(weight, 1.0);
			}
		}
		const double totalSceneWeight = std::accumulate(sceneWeights.begin(), sceneWeights.end(), 0.0);
		std::vector<double> sceneDurations(scenes.size());
		for (size_t i = 0; i < scenes.size(); ++i)
		{
			const double sceneContentDuration = renderDuration * sceneWeights[i] / totalSceneWeight;
			sceneDurations[i] = sceneContentDuration + (i + 1 < scenes.size() ? transitionDuration : 0.0);
		}
		std::wstring sceneWorkingDirectory;
		if (!scenes.empty())
		{
			const std::wstring& firstPath = scenes.front().path;
			size_t commonLength = firstPath.find_last_of(L"\\/");
			if (commonLength != std::wstring::npos) ++commonLength;
			for (const auto& scene : scenes)
			{
				commonLength = (std::min)(commonLength, scene.path.size());
				while (commonLength > 0 && _wcsnicmp(firstPath.c_str(), scene.path.c_str(), commonLength) != 0)
					--commonLength;
				const size_t slash = firstPath.find_last_of(L"\\/", commonLength > 0 ? commonLength - 1 : 0);
				commonLength = slash == std::wstring::npos ? 0 : slash + 1;
			}
			if (commonLength > 0) sceneWorkingDirectory = firstPath.substr(0, commonLength);
		}

		auto buildBaseCommand = [&](const std::vector<VideoScene>& renderScenes, const std::wstring& workingDirectory)
		{
			std::wostringstream command;
			command << L"\"" << ffmpegExecutable << L"\" -y -i " << QuoteWindowsArgument(wavPath);
			for (const auto& track : audioTracks)
				command << L" -stream_loop -1 -i " << QuoteWindowsArgument(track.path);
			for (size_t i = 0; i < renderScenes.size(); ++i)
			{
				const auto& scene = renderScenes[i];
				const std::wstring inputPath = !workingDirectory.empty() &&
					_wcsnicmp(scene.path.c_str(), workingDirectory.c_str(), workingDirectory.size()) == 0
					? scene.path.substr(workingDirectory.size()) : scene.path;
				if (scene.isVideo && scene.trimEndSeconds > scene.trimStartSeconds)
					command << L" -ss " << std::fixed << std::setprecision(3) << scene.trimStartSeconds
						<< L" -t " << (scene.trimEndSeconds - scene.trimStartSeconds) << L" -i " << QuoteWindowsArgument(inputPath);
				else if (scene.isVideo)
					command << L" -ss " << std::fixed << std::setprecision(3) << (std::max)(0.0, scene.trimStartSeconds)
						<< L" -stream_loop -1 -t " << sceneDurations[i] << L" -i " << QuoteWindowsArgument(inputPath);
				else
					command << L" -framerate 30 -i " << QuoteWindowsArgument(inputPath);
			}
			return command.str();
		};
		TemporarySceneStaging stagedSceneFiles;
		std::vector<VideoScene> stagedScenes;
		const std::vector<VideoScene>* renderScenes = &scenes;
		std::wstring renderWorkingDirectory = sceneWorkingDirectory;
		std::wstring baseCommand = buildBaseCommand(*renderScenes, renderWorkingDirectory);

		auto pictureFilters = [&](const VideoScene& scene)
		{
			const int zoomPercent = static_cast<int>((std::clamp)(scene.zoom, 1.0, 2.0) * 100.0);
			std::wostringstream filters;
			filters << L"scale=" << frameWidth << L":" << frameHeight
				<< L":force_original_aspect_ratio=increase,crop=" << frameWidth << L":" << frameHeight
				<< L",scale=trunc(iw*" << zoomPercent << L"/100/2)*2:trunc(ih*" << zoomPercent << L"/100/2)*2,crop="
				<< frameWidth << L":" << frameHeight << L",eq=brightness=" << std::fixed << std::setprecision(2)
				<< (std::clamp)(scene.brightness, -1.0, 1.0);
			return filters.str();
		};
		std::wostringstream filterGraph;
		filterGraph << std::fixed;
		for (size_t i = 0; i < scenes.size(); ++i)
		{
			filterGraph << L"[" << firstSceneInput + i << L":v]" << pictureFilters(scenes[i]);
			if (scenes[i].isVideo && scenes[i].trimEndSeconds > scenes[i].trimStartSeconds)
				filterGraph << L",tpad=stop_mode=clone:stop_duration=" << (std::max)(0.0,
					sceneDurations[i] - (scenes[i].trimEndSeconds - scenes[i].trimStartSeconds));
			filterGraph << L",setsar=1,format=yuv420p";
			// A still image is decoded and scaled once, then that finished frame is repeated.
			if (!scenes[i].isVideo)
				filterGraph << L",loop=loop=" << static_cast<long long>(std::ceil(sceneDurations[i] * 30.0))
					<< L":size=1:start=0,setpts=N/(30*TB)";
			filterGraph << L",fps=30,settb=AVTB,trim=duration="
				<< std::setprecision(3) << sceneDurations[i] << L",setpts=PTS-STARTPTS[v" << i << L"];";
		}
		std::wstring lastVideoLabel = L"v0";
		if (transitionsEnabled)
		{
			double sceneOffset = 0.0;
			for (size_t i = 1; i < scenes.size(); ++i)
			{
				sceneOffset += sceneDurations[i - 1] - transitionDuration;
				const std::wstring nextLabel = L"xfade" + std::to_wstring(i);
				const std::wstring transitionName = transition == L"wipeleft" || transition == L"smoothleft" ? transition : L"fade";
				filterGraph << L"[" << lastVideoLabel << L"][v" << i
					<< L"]xfade=transition=" << transitionName << L":duration=" << std::fixed << std::setprecision(3)
					<< transitionDuration << L":offset=" << sceneOffset << L"[" << nextLabel << L"];";
				lastVideoLabel = nextLabel;
			}
		}
		else if (scenes.size() > 1)
		{
			for (size_t i = 0; i < scenes.size(); ++i)
				filterGraph << L"[v" << i << L"]";
			filterGraph << L"concat=n=" << scenes.size() << L":v=1:a=0[concatenated];";
			lastVideoLabel = L"concatenated";
		}
		const size_t captionGraphStart = filterGraph.str().size();
		const std::wstring captionInputLabel = L"[" + lastVideoLabel + L"]";
		const wchar_t* captionPrimaryColor = captionColor == 1 ? L"&H0000FFFF&" : L"&H00FFFFFF&";
		filterGraph << L"[" << lastVideoLabel << L"]subtitles=filename='"
			<< EscapeFilterPath(captionPath)
			<< L"':force_style='FontName=Arial,FontSize=" << (std::clamp)(captionFontSize, 14, 72)
			<< L",PrimaryColour=" << captionPrimaryColor
			<< L",OutlineColour=&H000000&,BorderStyle=1,Outline=2,Shadow=1,Alignment=2,MarginV="
			<< (std::clamp)(captionMarginV, 0, 400) << L"'[captioned]";
		std::wstring titleAssPath;
		if (!titleText.empty())
		{
			titleAssPath = outputPath + L".title.ass";
			std::wstring assTitle = titleText;
			for (size_t position = 0; (position = assTitle.find(L'\\', position)) != std::wstring::npos; position += 2) assTitle.replace(position, 1, L"\\\\");
			for (size_t position = 0; (position = assTitle.find(L'{', position)) != std::wstring::npos; position += 2) assTitle.replace(position, 1, L"\\{");
			for (size_t position = 0; (position = assTitle.find(L'}', position)) != std::wstring::npos; position += 2) assTitle.replace(position, 1, L"\\}");
			for (size_t position = 0; (position = assTitle.find(L'\n', position)) != std::wstring::npos;) assTitle.replace(position, 1, L"\\N");
			for (size_t position = 0; (position = assTitle.find(L'\r', position)) != std::wstring::npos;) assTitle.erase(position, 1);
			const std::string assUtf8 = ToUtf8(
				L"[Script Info]\nScriptType: v4.00+\nPlayResX: 1920\nPlayResY: 1080\n[V4+ Styles]\n"
				L"Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
				L"Style: Title,Arial,52,&H00FFFFFF,&H000000FF,&H00000000,&H80000000,-1,0,0,0,100,100,0,0,1,3,1,8,50,50,100,1\n"
				L"[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\nDialogue: 0,0:00:00.00,0:00:05.00,Title,,0,0,0,," + assTitle + L"\n");
			std::ofstream assFile(titleAssPath, std::ios::binary | std::ios::trunc);
			if (assUtf8.empty() || !assFile || !assFile.write(assUtf8.data(), static_cast<std::streamsize>(assUtf8.size())))
			{
				errorMessage = L"Could not prepare the title overlay file.";
				return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
			}
			filterGraph << L";[captioned]subtitles=filename='" << EscapeFilterPath(titleAssPath) << L"'[video]";
		}
		else filterGraph << L";[captioned]null[video]";
		const size_t audioGraphStart = filterGraph.str().size();
		if (!audioTracks.empty())
		{
			if (normalizeAudio)
				filterGraph << L";[0:a]loudnorm=I=-13:LRA=11:TP=-1,aresample=48000,asplit=2[voice][sidechainvoice]";
			else filterGraph << L";[0:a]anull[voice]";
			for (size_t i = 0; i < audioTracks.size(); ++i)
			{
				const AudioTrack& track = audioTracks[i];
				const double delaySeconds = (std::max)(0.0, track.delaySeconds);
				const double delayMilliseconds = delaySeconds * 1000.0;
				const double audibleDuration = (std::max)(0.001, audioDuration - delaySeconds);
				const double fadeOutStart = (std::max)(0.0, audibleDuration - (std::max)(0.0, track.fadeOutSeconds));
				filterGraph << L";[" << (i + 1) << L":a]atrim=duration=" << std::fixed << std::setprecision(3) << audibleDuration
					<< L",asetpts=PTS-STARTPTS,volume=" << (std::clamp)(track.volume, 0.0, 1.0);
				if (track.fadeInSeconds > 0.0)
					filterGraph << L",afade=t=in:st=0:d=" << std::setprecision(3) << track.fadeInSeconds;
				if (track.fadeOutSeconds > 0.0)
					filterGraph << L",afade=t=out:st=" << std::setprecision(3) << fadeOutStart << L":d=" << track.fadeOutSeconds;
				filterGraph << L",adelay=" << std::setprecision(0) << delayMilliseconds << L"|" << delayMilliseconds
					<< L"[music" << i << L"]";
			}
			filterGraph << L";";
			for (size_t i = 0; i < audioTracks.size(); ++i) filterGraph << L"[music" << i << L"]";
			filterGraph << L"amix=inputs=" << audioTracks.size() << L":duration=longest:dropout_transition=0:normalize=0[musicmix];";
			if (normalizeAudio)
				filterGraph << L"[musicmix][sidechainvoice]sidechaincompress=threshold=0.03:ratio=8:attack=20:release=300[ducked];[voice][ducked]amix=inputs=2:duration=first:dropout_transition=0:normalize=0,alimiter=limit=0.89:level=false[audio]";
			else filterGraph << L"[voice][musicmix]amix=inputs=2:duration=first:dropout_transition=0:normalize=0,alimiter=limit=0.89:level=false[audio]";
		}
		else filterGraph << L";[0:a]" << (normalizeAudio ? L"loudnorm=I=-13:LRA=11:TP=-1,aresample=48000" : L"anull") << L"[audio]";
		const std::wstring filterScriptPath = outputPath + L".filtergraph.txt";
		const std::string filterGraphUtf8 = ToUtf8(filterGraph.str());
		std::ofstream filterScript(filterScriptPath, std::ios::binary | std::ios::trunc);
		if (filterGraphUtf8.empty() || !filterScript ||
			!filterScript.write(filterGraphUtf8.data(), static_cast<std::streamsize>(filterGraphUtf8.size())))
		{
			if (!titleAssPath.empty()) DeleteFileW(titleAssPath.c_str());
			errorMessage = L"Could not write the temporary FFmpeg filter graph required for a large scene export.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		filterScript.close();
		if (!filterScript)
		{
			DeleteFileW(filterScriptPath.c_str());
			if (!titleAssPath.empty()) DeleteFileW(titleAssPath.c_str());
			errorMessage = L"Could not finish writing the temporary FFmpeg filter graph.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		const std::wstring logPath = outputPath + L".ffmpeg.log";
		const std::wstring progressPath = outputPath + L".progress";
		std::wstring commandLimitError;
		auto runEncoder = [&](const std::wstring& encoderOptions, const std::wstring& encoderName, std::wstring& processError) -> HRESULT
		{
			PostVideoStatus(owner, encoderName + L" | Starting FFmpeg...");
			DeleteFileW(progressPath.c_str());
			std::wstring commandLine = baseCommand + L" -/filter_complex " + QuoteWindowsArgument(filterScriptPath) +
				L" -map \"[video]\" -map \"[audio]\" -pix_fmt yuv420p -r 30 -s " +
				std::to_wstring(frameWidth) + L"x" + std::to_wstring(frameHeight) + L" -threads 0 -progress " +
				QuoteWindowsArgument(progressPath) + L" -nostats " + encoderOptions +
				L" -c:a aac -b:a 192k -movflags +faststart -shortest";
			if (previewSeconds > 0.0)
				{
					commandLine += L" -t " + std::to_wstring(renderDuration);
				}
			commandLine += L" " + QuoteWindowsArgument(outputPath);
			if (commandLine.size() >= 30000 && stagedSceneFiles.directory.empty())
			{
				PostVideoStatus(owner, L"Shortening scene paths automatically to fit Windows' process-start limit...");
				if (!stagedSceneFiles.Create(scenes, stagedScenes, processError))
				{
					commandLimitError = processError;
					return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
				}
				renderScenes = &stagedScenes;
				renderWorkingDirectory = stagedSceneFiles.directory + L"\\";
				baseCommand = buildBaseCommand(*renderScenes, renderWorkingDirectory);
				commandLine = baseCommand + L" -/filter_complex " + QuoteWindowsArgument(filterScriptPath) +
					L" -map \"[video]\" -map \"[audio]\" -pix_fmt yuv420p -r 30 -s " +
					std::to_wstring(frameWidth) + L"x" + std::to_wstring(frameHeight) + L" -threads 0 -progress " +
					QuoteWindowsArgument(progressPath) + L" -nostats " + encoderOptions +
					L" -c:a aac -b:a 192k -movflags +faststart -shortest";
				if (previewSeconds > 0.0) commandLine += L" -t " + std::to_wstring(renderDuration);
				commandLine += L" " + QuoteWindowsArgument(outputPath);
			}
			if (commandLine.size() >= 32767)
			{
				processError = L"The FFmpeg command remains over Windows' process-start limit after automatically shortening scene paths. Shorten the output, narration, or music paths, or reduce the number of scenes.";
				commandLimitError = processError;
				return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
			}
			std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
			mutableCommand.push_back(L'\0');
			SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
			HANDLE nullOutput = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
				&security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
				CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (nullOutput == INVALID_HANDLE_VALUE || errorLog == INVALID_HANDLE_VALUE)
			{
				const DWORD error = GetLastError();
				if (nullOutput != INVALID_HANDLE_VALUE) CloseHandle(nullOutput);
				if (errorLog != INVALID_HANDLE_VALUE) CloseHandle(errorLog);
				processError = L"Could not prepare FFmpeg output handles: " + HResultMessage(HRESULT_FROM_WIN32(error));
				return HRESULT_FROM_WIN32(error);
			}
			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES;
			startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
			startup.hStdOutput = nullOutput;
			startup.hStdError = errorLog;
			PROCESS_INFORMATION process{};
			const BOOL created = StartProcess(ffmpegExecutable.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW,
			renderWorkingDirectory.empty() ? nullptr : renderWorkingDirectory.c_str(), &startup, &process);
			CloseHandle(nullOutput);
			CloseHandle(errorLog);
			if (!created)
			{
				const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
				processError = L"Could not start FFmpeg: " + HResultMessage(error);
				DeleteFileW(logPath.c_str());
				return error;
			}
			const ULONGLONG startTime = GetTickCount64();
			ULONGLONG lastUpdate = 0;
			long long renderedMicroseconds = 0;
			DWORD waitResult = WAIT_TIMEOUT;
			while ((waitResult = WaitForSingleObject(process.hProcess, 500)) == WAIT_TIMEOUT)
			{
				long long latestMicroseconds = renderedMicroseconds;
				if (ReadFfmpegProgress(progressPath, latestMicroseconds) && latestMicroseconds > renderedMicroseconds)
					renderedMicroseconds = latestMicroseconds;
				const ULONGLONG now = GetTickCount64();
				if (now - lastUpdate >= 1000)
				{
					const double elapsedSeconds = static_cast<double>(now - startTime) / 1000.0;
					const double renderedSeconds = static_cast<double>(renderedMicroseconds) / 1000000.0;
					const double fraction = (std::min)(renderedSeconds / renderDuration, 0.999);
					if (fraction > 0.0)
					{
						const double remainingSeconds = elapsedSeconds * (1.0 - fraction) / fraction;
						PostVideoProgress(owner, encoderName, static_cast<unsigned int>(fraction * 100.0),
							FormatRemainingTime(remainingSeconds), FormatRemainingTime(elapsedSeconds));
					}
					else
					{
						PostVideoStatus(owner, L"Stage 2/3: " + encoderName + L" | Preparing frames | elapsed " +
							FormatRemainingTime(elapsedSeconds));
					}
					lastUpdate = now;
				}
			}
			DWORD exitCode = 0;
			HRESULT result = waitResult == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exitCode)
				? (exitCode == 0 ? S_OK : HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED))
				: HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			if (FAILED(result))
			{
				HANDLE logFile = CreateFileW(logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
					nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (logFile != INVALID_HANDLE_VALUE)
				{
					processError = ReadLogTail(logFile);
					CloseHandle(logFile);
				}
			}
			if (SUCCEEDED(result)) DeleteFileW(logPath.c_str());
			DeleteFileW(progressPath.c_str());
			return result;
		};

		// Long timelines: render a few scenes at a time, then join the parts without re-encoding.
		const std::wstring partsFolder = outputPath + L".parts";
		auto runBatched = [&](const std::wstring& encoderOptions, const std::wstring& encoderName, std::wstring& processError) -> HRESULT
		{
			std::vector<BatchScene> batchScenes;
			for (size_t i = 0; i < scenes.size(); ++i)
			{
				const VideoScene& scene = scenes[i];
				batchScenes.push_back({ QuoteWindowsArgument(scene.path), scene.isVideo, scene.trimStartSeconds,
					scene.trimEndSeconds, pictureFilters(scene), sceneDurations[i] });
			}
			const std::wstring transitionName = transition == L"wipeleft" || transition == L"smoothleft" ? transition : L"fade";
			const std::vector<RenderBatch> batches = PlanRenderBatches(batchScenes, transitionDuration,
				transitionName, renderDuration, ScenesPerBatch);
			if (!CreateDirectoryW(partsFolder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
			{
				processError = L"Could not create the temporary folder " + partsFolder;
				return HRESULT_FROM_WIN32(GetLastError());
			}
			std::vector<std::wstring> temporaryFiles;
			auto cleanUp = [&]()
			{
				// A process that was just stopped can hold its files for a moment
				for (int attempt = 0; attempt < 20; ++attempt)
				{
					for (const auto& file : temporaryFiles) DeleteFileW(file.c_str());
					if (RemoveDirectoryW(partsFolder.c_str()) || GetLastError() != ERROR_DIR_NOT_EMPTY) break;
					Sleep(100);
				}
			};
			auto writeText = [&](const std::wstring& path, const std::wstring& text)
			{
				temporaryFiles.push_back(path);
				const std::string utf8 = ToUtf8(text);
				std::ofstream file(path, std::ios::binary | std::ios::trunc);
				file.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
				file.close();
				return !utf8.empty() && static_cast<bool>(file);
			};
			// The caption and title filters, fed from the batch instead of the full timeline.
			const std::wstring fullGraph = filterGraph.str();
			const std::wstring captionGraph = fullGraph.substr(captionGraphStart + captionInputLabel.size(),
				audioGraphStart - captionGraphStart - captionInputLabel.size());
			const ULONGLONG startTime = GetTickCount64();
			// Prepare every part first, then render several of them at the same time.
			std::wstring partList;
			std::vector<std::wstring> commands;
			std::vector<std::wstring> partLogs;
			for (size_t index = 0; index < batches.size(); ++index)
			{
				const RenderBatch& batch = batches[index];
				const std::wstring stem = partsFolder + L"\\part" + std::to_wstring(index);
				const std::wstring name = L"part" + std::to_wstring(index) + L".mp4";
				const std::wstring partPath = stem + L".mp4";
				const std::wstring scriptPath = stem + L".txt";
				std::wostringstream graph;
				// Whole frame numbers put captions on exactly the same frames as a single pass.
				graph << batch.graph << L";[batch]settb=1/30,setpts=N+" << batch.firstFrame << L"," << captionGraph << L";[video]setpts=PTS-STARTPTS[part]";
				temporaryFiles.push_back(partPath);
				temporaryFiles.push_back(stem + L".log");
				partLogs.push_back(stem + L".log");
				if (!writeText(scriptPath, graph.str()))
				{
					processError = L"Could not write a temporary filter file. Check free disk space.";
					cleanUp();
					return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
				}
				commands.push_back(QuoteWindowsArgument(ffmpegExecutable) + L" -y" + batch.inputs +
					L" -/filter_complex " + QuoteWindowsArgument(scriptPath) + L" -map \"[part]\" -an -r 30 -pix_fmt yuv420p " +
					encoderOptions + L" -frames:v " + std::to_wstring(batch.frames) + L" " + QuoteWindowsArgument(partPath));
				partList += L"file '" + name + L"'\n";
			}

			MEMORYSTATUSEX memory{ sizeof(memory) };
			GlobalMemoryStatusEx(&memory);
			const size_t jobs = (std::min)(batches.size(),
				ParallelRenderJobs(std::thread::hardware_concurrency(), memory.ullAvailPhys));
			std::atomic<size_t> nextPart{ 0 }, finishedParts{ 0 }, runningWorkers{ jobs };
			std::atomic<bool> failed{ false };
			std::mutex failureLock;
			HRESULT failure = S_OK;
			CancelScope* const cancelScope = t_cancelScope;
			auto renderParts = [&]()
			{
				const UseCancelScope useScope(cancelScope);
				for (size_t index = nextPart++; index < commands.size() && !failed; index = nextPart++)
				{
					std::wstring error;
					HRESULT result = RunFfmpegCommand(commands[index], renderWorkingDirectory, partLogs[index], error);
					// One retry covers a passing problem without losing the finished parts.
					if (FAILED(result)) result = RunFfmpegCommand(commands[index], renderWorkingDirectory, partLogs[index], error);
					if (FAILED(result))
					{
						const std::lock_guard<std::mutex> lock(failureLock);
						if (!failed.exchange(true))
						{
							failure = result;
							processError = L"Part " + std::to_wstring(index + 1) + L" of " + std::to_wstring(commands.size()) +
								L" failed.\r\n" + error;
							CopyFileW(partLogs[index].c_str(), logPath.c_str(), FALSE);
						}
					}
					else ++finishedParts;
				}
				--runningWorkers;
			};
			std::vector<std::thread> workers;
			for (size_t i = 0; i < jobs; ++i) workers.emplace_back(renderParts);
			while (runningWorkers > 0)
			{
				const size_t done = finishedParts;
				const double elapsed = static_cast<double>(GetTickCount64() - startTime) / 1000.0;
				PostVideoProgress(owner, encoderName + L" " + std::to_wstring(done) + L"/" + std::to_wstring(commands.size()) +
					L" parts, " + std::to_wstring(jobs) + L" at once",
					static_cast<unsigned int>(done * 100 / commands.size()),
					done ? FormatRemainingTime(elapsed * (commands.size() - done) / done) : std::wstring(L"calculating"),
					FormatRemainingTime(elapsed));
				Sleep(500);
			}
			for (auto& worker : workers) worker.join();
			if (failed)
			{
				cleanUp();
				return failure;
			}

			PostVideoStatus(owner, L"Stage 2/3: Joining the parts and adding audio...");
			const std::wstring listPath = partsFolder + L"\\parts.txt";
			const std::wstring audioScriptPath = partsFolder + L"\\audio.txt";
			if (!writeText(listPath, partList) || !writeText(audioScriptPath, fullGraph.substr(audioGraphStart + 1)))
			{
				processError = L"Could not write the temporary join files. Check free disk space.";
				cleanUp();
				return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
			}
			std::wstring command = QuoteWindowsArgument(ffmpegExecutable) + L" -y -i " + QuoteWindowsArgument(wavPath);
			for (const auto& track : audioTracks)
				command += L" -stream_loop -1 -i " + QuoteWindowsArgument(track.path);
			command += L" -f concat -safe 0 -i " + QuoteWindowsArgument(listPath) +
				L" -/filter_complex " + QuoteWindowsArgument(audioScriptPath) +
				L" -map " + std::to_wstring(audioTracks.size() + 1) + L":v -map \"[audio]\" -c:v copy -c:a aac -b:a 192k" +
				L" -movflags +faststart -t " + std::to_wstring(renderDuration) + L" " + QuoteWindowsArgument(outputPath);
			const HRESULT result = RunFfmpegCommand(command, L"", logPath, processError);
			cleanUp();
			if (SUCCEEDED(result)) DeleteFileW(logPath.c_str());
			return result;
		};
		auto render = [&](const std::wstring& encoderOptions, const std::wstring& encoderName, std::wstring& processError) -> HRESULT
		{
			return scenes.size() > ScenesPerBatch
				? runBatched(encoderOptions, encoderName, processError)
				: runEncoder(encoderOptions, encoderName, processError);
		};

		std::wstring qsvError;
		HRESULT result = E_FAIL;
		if (preferHardwareEncoder)
		{
			result = render(GetOptimalEncoderOptions(true, g_performanceSettings.renderProfile), L"Quick Sync GPU", qsvError);
			usedHardwareEncoder = SUCCEEDED(result);
		}
		if (FAILED(result) && result != HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE) && !TaskCancelled())
		{
			usedCpuFallback = preferHardwareEncoder;
			if (preferHardwareEncoder && GetFileAttributesW(logPath.c_str()) != INVALID_FILE_ATTRIBUTES)
			{
				const std::wstring quickSyncLogPath = outputPath + L".ffmpeg-qsv.log";
				DeleteFileW(quickSyncLogPath.c_str());
				CopyFileW(logPath.c_str(), quickSyncLogPath.c_str(), FALSE);
			}
			if (GetFileAttributesW(outputPath.c_str()) != INVALID_FILE_ATTRIBUTES) DeleteFileW(outputPath.c_str());
			if (preferHardwareEncoder)
			{
				PostVideoStatus(owner, L"Quick Sync GPU unavailable; retrying with CPU encoding...");
			}
			std::wstring cpuError;
			result = render(GetOptimalEncoderOptions(false, g_performanceSettings.renderProfile), L"CPU", cpuError);
			if (FAILED(result))
			{
				errorMessage = preferHardwareEncoder
					? L"Quick Sync GPU encoding failed. " + qsvError + L"\n\nCPU fallback also failed. " + cpuError
					: L"CPU encoding failed. " + cpuError;
			}
		}
		renderElapsedMilliseconds = GetTickCount64() - renderStageStart;
		if (FAILED(result))
		{
			if (result == HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE))
			{
				errorMessage = !commandLimitError.empty() ? commandLimitError :
					(preferHardwareEncoder && !qsvError.empty()
						? qsvError
						: L"The FFmpeg command exceeds Windows' process-start limit after automatic path shortening.");
			}
			errorMessage += L"\r\n\r\nDiagnostic files were kept for retry/troubleshooting:\r\n" +
				filterScriptPath + L"\r\n" + logPath;
			if (preferHardwareEncoder) errorMessage += L"\r\n" + outputPath + L".ffmpeg-qsv.log";
			return result;
		}
		DeleteFileW(filterScriptPath.c_str());
		if (!titleAssPath.empty()) DeleteFileW(titleAssPath.c_str());
		if (useCustomCaptions && _wcsicmp(captionPath.c_str(), (outputPath + L".srt").c_str()) != 0 &&
			!CopyFileW(captionPath.c_str(), (outputPath + L".srt").c_str(), TRUE))
		{
			errorMessage = L"The video rendered, but the selected captions could not be copied next to the MP4. " +
				HResultMessage(HRESULT_FROM_WIN32(GetLastError()));
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		const std::wstring encoderUsed = usedHardwareEncoder ? L"Quick Sync GPU" : L"CPU";
		PostVideoStatus(owner, L"Stage 2/3: Video render complete with " + encoderUsed + L" in " +
			FormatRemainingTime(static_cast<double>(GetTickCount64() - renderStageStart) / 1000.0));

		const std::wstring creditsPath = outputPath + L".credits.txt";
		std::wofstream credits(creditsPath);
		if (!credits)
		{
			errorMessage = L"The video was created, but the image-credit note could not be written.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		credits << L"Image files used:\n";
		for (const auto& scene : scenes)
		{
			credits << scene.path << L"\n";
		}
		credits << L"\nBefore publishing, verify each image/video's licence and add the creator, licence, and source URL to your YouTube description.\n"
			<< L"Wikimedia Commons search: https://commons.wikimedia.org/wiki/Special:MediaSearch?type=image\n";
		return S_OK;
	}

	struct YouTubeChapter
	{
		double seconds = 0.0;
		std::wstring title;
	};

	std::vector<YouTubeChapter> BuildYouTubeChapters(const std::wstring& narration, double duration)
	{
		std::vector<YouTubeChapter> chapters;
		if (!std::isfinite(duration) || duration < 30.0)
		{
			return chapters;
		}

		std::vector<std::pair<size_t, std::wstring>> headings;
		size_t contentPosition = 0;
		size_t totalContent = 0;
		std::wistringstream lines(narration);
		std::wstring line;
		while (std::getline(lines, line))
		{
			std::wstring heading = line;
			if (heading.rfind(L"## ", 0) == 0) heading.erase(0, 3);
			while (!heading.empty() && iswspace(heading.front())) heading.erase(heading.begin());
			while (!heading.empty() && iswspace(heading.back())) heading.pop_back();
			const bool isChapterHeading = heading.size() >= 7 && _wcsnicmp(heading.c_str(), L"Chapter", 7) == 0 &&
				(heading.size() == 7 || iswspace(heading[7]) || heading[7] == L':' || heading[7] == L'#');
			if (isChapterHeading)
			{
				if (line.rfind(L"## ", 0) != 0) heading = line;
				if (!heading.empty()) headings.emplace_back(contentPosition, std::move(heading));
				continue;
			}

			if (_wcsnicmp(line.c_str(), L"Host:", 5) == 0 || _wcsnicmp(line.c_str(), L"Guest:", 6) == 0)
			{
				const size_t labelEnd = line.find(L':');
				line.erase(0, labelEnd + 1);
			}
			contentPosition += line.size() + 1;
			totalContent = contentPosition;
		}

		for (const auto& heading : headings)
		{
			const double fraction = totalContent == 0 ? 0.0 :
				static_cast<double>(heading.first) / static_cast<double>(totalContent);
			const double seconds = chapters.empty() ? 0.0 : fraction * duration;
			if (seconds < duration && (chapters.empty() || seconds - chapters.back().seconds >= 10.0))
			{
				chapters.push_back({ seconds, heading.second });
			}
		}
		return chapters;
	}

	std::string FormatYouTubeTimestamp(double seconds)
	{
		const unsigned long long totalSeconds = static_cast<unsigned long long>((std::max)(0.0, seconds));
		std::ostringstream timestamp;
		timestamp << std::setfill('0') << std::setw(2) << totalSeconds / 3600 << ':'
			<< std::setw(2) << (totalSeconds / 60) % 60 << ':' << std::setw(2) << totalSeconds % 60;
		return timestamp.str();
	}

	HRESULT CreateYouTubePackage(HWND owner, const std::wstring& ffmpegExecutable, const std::wstring& videoPath,
		const std::wstring& wavPath, const std::wstring& narration, int videoFormat, std::wstring& warning,
		ULONGLONG& elapsedMilliseconds)
	{
		elapsedMilliseconds = 0;
		const ULONGLONG stageStart = GetTickCount64();
		PostVideoStatus(owner, L"Stage 3/3: Writing YouTube metadata and thumbnail...");
		double audioDuration = 0.0;
		if (!ReadWaveDuration(wavPath, audioDuration) || !std::isfinite(audioDuration) || audioDuration <= 0.0)
		{
			warning = L"The video was exported, but YouTube chapters and metadata could not be created because the narration duration could not be read.";
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		const std::vector<YouTubeChapter> chapters = BuildYouTubeChapters(narration, audioDuration);
		const std::wstring chaptersPath = videoPath + L".chapters.txt";
		std::ofstream chapterFile(chaptersPath, std::ios::binary | std::ios::trunc);
		if (!chapterFile)
		{
			warning = L"The video was exported, but its YouTube chapters file could not be written.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		if (chapters.empty())
		{
			chapterFile << "Chapter times are estimated from script positions. YouTube requires at least 3 chapters, at least 10 seconds apart, and a video of 30 seconds or more.\r\n"
				<< "Add chapter markers on separate lines, for example: Chapter 1: Introduction or ## Chapter 1: Introduction.\r\n";
		}
		else
		{
			for (const auto& chapter : chapters)
			{
				const std::string utf8Chapter = ToUtf8(chapter.title);
				chapterFile << FormatYouTubeTimestamp(chapter.seconds) << " " << utf8Chapter << "\r\n";
			}
		}
		chapterFile.close();
		std::wistringstream descriptionLines(narration);
		std::wstring descriptionText;
		std::wstring descriptionLine;
		while (std::getline(descriptionLines, descriptionLine))
		{
			if (descriptionLine.rfind(L"## ", 0) == 0) descriptionLine.erase(0, 3);
			if (!descriptionText.empty()) descriptionText += L"\n";
			descriptionText += descriptionLine;
		}
		std::wstring title = narration;
		if (title.rfind(L"## ", 0) == 0) title.erase(0, 3);
		const size_t lineEnd = title.find_first_of(L"\r\n");
		if (lineEnd != std::wstring::npos)
		{
			title.resize(lineEnd);
		}
		const size_t sentenceEnd = title.find_first_of(L".!?");
		if (sentenceEnd != std::wstring::npos)
		{
			title.resize(sentenceEnd);
		}
		while (!title.empty() && iswspace(title.back()))
		{
			title.pop_back();
		}
		if (title.size() > 90)
		{
			title.resize(87);
			title += L"...";
		}
		if (title.empty())
		{
			title = L"New video";
		}
		const std::wstring metadataPath = videoPath + L".youtube.txt";
		std::ofstream metadata(metadataPath, std::ios::binary | std::ios::trunc);
		const std::string utf8Title = ToUtf8(title);
		const std::string utf8Narration = ToUtf8(descriptionText);
		if (!metadata || utf8Title.empty() || utf8Narration.empty())
		{
			warning = L"The video was exported, but the YouTube title/description draft could not be written.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		metadata << "Suggested title (edit before publishing):\r\n" << utf8Title
			<< "\r\n\r\nSuggested description (edit and verify before publishing):\r\n"
			<< utf8Narration
			<< "\r\n\r\nVisual media: review the accompanying .credits.txt file and add creator, licence, and source details.\r\n";
		if (!chapters.empty())
		{
			metadata << "\r\nYouTube chapters (review before publishing):\r\n";
			for (const auto& chapter : chapters)
			{
				metadata << FormatYouTubeTimestamp(chapter.seconds) << " " << ToUtf8(chapter.title) << "\r\n";
			}
		}
		metadata.close();
		if (!metadata.good())
		{
			warning = L"The video was exported, but writing the YouTube metadata draft failed.";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}

		const std::wstring thumbnailPath = videoPath + L".thumbnail.jpg";
		const std::wstring logPath = videoPath + L".thumbnail.log";
		const int thumbnailWidth = videoFormat == 1 ? 720 : 1280;
		const int thumbnailHeight = videoFormat == 1 ? 1280 : (videoFormat == 2 ? 720 : 720);
		const std::wstring thumbnailFilter = L"scale=" + std::to_wstring(thumbnailWidth) + L":" +
			std::to_wstring(thumbnailHeight) + L":force_original_aspect_ratio=decrease,pad=" +
			std::to_wstring(thumbnailWidth) + L":" + std::to_wstring(thumbnailHeight) + L":(ow-iw)/2:(oh-ih)/2";
		const std::wstring command = QuoteWindowsArgument(ffmpegExecutable) + L" -y -ss 1 -i " +
			QuoteWindowsArgument(videoPath) + L" -frames:v 1 -vf " + QuoteWindowsArgument(thumbnailFilter) +
			L" -q:v 2 " + QuoteWindowsArgument(thumbnailPath);
		std::vector<wchar_t> mutableCommand(command.begin(), command.end());
		mutableCommand.push_back(L'\0');
		HANDLE nullOutput = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (nullOutput == INVALID_HANDLE_VALUE || errorLog == INVALID_HANDLE_VALUE)
		{
			const HRESULT result = HRESULT_FROM_WIN32(GetLastError());
			if (nullOutput != INVALID_HANDLE_VALUE) CloseHandle(nullOutput);
			if (errorLog != INVALID_HANDLE_VALUE) CloseHandle(errorLog);
			warning = L"The video and metadata draft were saved, but thumbnail export could not be prepared.";
			return result;
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		startup.hStdOutput = nullOutput;
		startup.hStdError = errorLog;
		PROCESS_INFORMATION process{};
		const BOOL created = StartProcess(ffmpegExecutable.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW,
			nullptr, &startup, &process);
		CloseHandle(nullOutput);
		CloseHandle(errorLog);
		if (!created)
		{
			warning = L"The video and metadata draft were saved, but FFmpeg could not start thumbnail export.";
			return HRESULT_FROM_WIN32(GetLastError());
		}
		DWORD waitResult = WAIT_TIMEOUT;
		ULONGLONG lastUpdate = stageStart;
		while ((waitResult = WaitForSingleObject(process.hProcess, 1000)) == WAIT_TIMEOUT)
		{
			const ULONGLONG now = GetTickCount64();
			if (now - lastUpdate >= 1000)
			{
				PostVideoStatus(owner, L"Stage 3/3: Export package and thumbnail | elapsed " +
					FormatRemainingTime(static_cast<double>(now - stageStart) / 1000.0));
				lastUpdate = now;
			}
		}
		DWORD exitCode = 0;
		const BOOL gotExitCode = GetExitCodeProcess(process.hProcess, &exitCode);
		const DWORD error = GetLastError();
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		DeleteFileW(logPath.c_str());
		elapsedMilliseconds = GetTickCount64() - stageStart;
		if (waitResult != WAIT_OBJECT_0 || !gotExitCode || exitCode != 0 || !FileMeetsMinimumSize(thumbnailPath, 1024))
		{
			warning = L"The video and metadata draft were saved, but the thumbnail could not be exported.";
			return HRESULT_FROM_WIN32(waitResult != WAIT_OBJECT_0 || !gotExitCode ? error : ERROR_PROCESS_ABORTED);
		}
		PostVideoStatus(owner, L"Stage 3/3: Metadata and thumbnail complete in " +
			FormatRemainingTime(static_cast<double>(elapsedMilliseconds) / 1000.0));
		return S_OK;
	}

	bool ChooseVideoPath(HWND owner, std::wstring& path)
	{
		wchar_t fileName[MAX_PATH] = L"youtube-video.mp4";
		OPENFILENAMEW dialog{};
		dialog.lStructSize = sizeof(dialog);
		dialog.hwndOwner = owner;
		dialog.lpstrFilter = L"MP4 video (*.mp4)\0*.mp4\0\0";
		dialog.lpstrFile = fileName;
		dialog.nMaxFile = ARRAYSIZE(fileName);
		dialog.lpstrDefExt = L"mp4";
		dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
		if (!GetSaveFileNameW(&dialog))
		{
			return false;
		}
		path = fileName;
		if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".mp4") != 0)
		{
			path += L".mp4";
		}
		return true;
	}

	struct VideoGenerationTask
	{
		std::wstring taskId;  // Unique task identifier for parallel queue tracking
		HWND owner = nullptr;
		std::wstring ffmpegExecutable;
		std::wstring wavPath;
		std::wstring narration;
		std::wstring speechText;
		std::wstring piperExecutable;
		std::wstring voiceModelPath;
		std::wstring kokoroVoice;
		std::wstring kokoroLanguageCode;
		std::wstring speechErrorDetail;
		std::wstring speechFailedStep;
		int speechRate = 0;
		int openVinoModel = 1;
		bool useKokoro = false;
		bool useOpenVino = false;
		bool podcastMode = false;
		std::wstring hostVoice;
		std::wstring guestVoice;
		DWORD hostEngine = 1;
		DWORD guestEngine = 1;
		DWORD hostVoiceSelection = 0;
		DWORD guestVoiceSelection = 3;
		bool generateNarration = false;
		bool useKinyarwanda = false;
		std::vector<VideoScene> scenes;
		std::vector<double> sceneTimingWeights;
		std::wstring backgroundAudioPath;
		std::vector<AudioTrack> additionalAudioTracks;
		std::wstring titleText;
		std::wstring customCaptionPath;
		std::wstring transition = L"fade";
		bool transitionsEnabled = true;
		int captionFontSize = 26;
		int captionMarginV = 60;
		int captionColor = 0;
		std::wstring outputPath;
		int videoFormat = 0;
		double musicVolume = 0.06;
		bool normalizeAudio = true;
		bool fadeMusic = true;
		bool preview = false;
		double previewDurationSeconds = 30.0;
		bool cleanupWavAfterExport = false;
		std::wstring errorMessage;
		HRESULT result = E_FAIL;
		bool preferHardwareEncoder = true;
		bool usedHardwareEncoder = false;
		bool usedCpuFallback = false;
		bool whisperWasSkipped = false;
		bool shortsHighlight = false;
		bool forceCaptionAlignment = false;
		std::wstring packageWarning;
		ULONGLONG whisperElapsedMilliseconds = 0;
		ULONGLONG renderElapsedMilliseconds = 0;
		ULONGLONG packageElapsedMilliseconds = 0;
		ULONGLONG totalElapsedMilliseconds = 0;
	};

	DWORD WINAPI GenerateVideoWorker(void* parameter)
	{
		const StayAwake stayAwake;
		const UseCancelScope useScope(&g_videoCancel);
		std::unique_ptr<VideoGenerationTask> task(static_cast<VideoGenerationTask*>(parameter));
		const ULONGLONG totalStart = GetTickCount64();
		task->result = S_OK;
		SetEncodingProcessPriority();  // Set high priority for encoding performance
		try
		{
			if (task->generateNarration)
			{
				PostVideoStatus(task->owner, L"Preparing narration from your script...");
				if (task->podcastMode)
				{
					task->result = RunPodcastSpeech(task->owner, task->speechText, task->wavPath,
						task->piperExecutable, task->voiceModelPath, task->speechRate,
						task->hostEngine, task->guestEngine, task->hostVoiceSelection, task->guestVoiceSelection,
						task->speechFailedStep, task->speechErrorDetail);
				}
				else if (task->useKinyarwanda)
				{
					task->result = RunKinyarwanda(task->owner, task->speechText, task->wavPath,
						task->speechRate, task->speechFailedStep, task->speechErrorDetail);
				}
				else if (task->useKokoro)
				{
					task->result = RunKokoro(task->owner, task->speechText, task->wavPath, task->kokoroVoice,
						task->speechRate, task->speechFailedStep, task->speechErrorDetail, false,
						task->useOpenVino, task->openVinoModel, false, L"af_sarah", L"am_michael", task->kokoroLanguageCode);
				}
				else
				{
					task->result = RunPiper(task->owner, task->piperExecutable, task->voiceModelPath, task->speechText,
						task->wavPath, task->speechRate, task->speechFailedStep, task->speechErrorDetail);
				}

				if (SUCCEEDED(task->result) && TaskCancelled()) task->result = CancelledResult;
				if (SUCCEEDED(task->result))
				{
					task->speechFailedStep = L"Making the generated narration comfortably loud without clipping";
					task->result = NormalizeSpeechWav(task->wavPath);
				}
				if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(task->wavPath, 44))
				{
					task->speechFailedStep = L"Checking the generated narration WAV";
					task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				}
				if (FAILED(task->result))
				{
					task->errorMessage = L"Speech generation failed while " + task->speechFailedStep + L".";
					if (!task->speechErrorDetail.empty()) task->errorMessage += L"\n\n" + task->speechErrorDetail;
				}
				else
				{
					PostMessageW(task->owner, VideoNarrationDoneMessage, 0, 0);
				}
			}
			if (SUCCEEDED(task->result) && task->shortsHighlight)
			{
				double narrationDuration = 0.0;
				if (!ReadWaveDuration(task->wavPath, narrationDuration))
				{
					task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
					task->errorMessage = L"Could not determine whether the selected narration fits within the 3-minute YouTube Shorts limit.";
				}
				else if (narrationDuration > 180.0)
				{
					task->result = HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
					task->errorMessage = L"This selection produces more than 3 minutes of speech. Select a shorter passage for a YouTube Short.";
				}
			}
			if (SUCCEEDED(task->result) && TaskCancelled()) task->result = CancelledResult;
			if (SUCCEEDED(task->result))
			{
				task->result = CreateYouTubeVideo(task->owner, task->ffmpegExecutable, task->wavPath, task->narration,
					task->scenes, task->sceneTimingWeights, task->backgroundAudioPath, task->additionalAudioTracks,
					task->titleText, task->customCaptionPath, task->transition, task->transitionsEnabled,
					task->captionFontSize, task->captionMarginV, task->captionColor, task->outputPath, task->videoFormat,
					task->musicVolume, task->normalizeAudio, task->fadeMusic, task->preferHardwareEncoder,
					task->preview ? task->previewDurationSeconds : 0.0, task->forceCaptionAlignment, task->errorMessage,
					task->usedHardwareEncoder, task->usedCpuFallback, task->whisperWasSkipped,
					task->whisperElapsedMilliseconds, task->renderElapsedMilliseconds);
			}
			if (SUCCEEDED(task->result) && !task->preview)
			{
				CreateYouTubePackage(task->owner, task->ffmpegExecutable, task->outputPath, task->wavPath,
					task->narration, task->videoFormat, task->packageWarning, task->packageElapsedMilliseconds);
			}
		}
		catch (const std::exception& error)
		{
			const int length = MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, nullptr, 0);
			if (length > 1)
			{
				task->errorMessage.resize(static_cast<size_t>(length));
				MultiByteToWideChar(CP_UTF8, 0, error.what(), -1, task->errorMessage.data(), length);
				task->errorMessage.pop_back();
			}
			task->result = E_FAIL;
		}
		// A video that was already finished when Cancel was pressed is kept
		if (FAILED(task->result) && TaskCancelled()) task->result = CancelledResult;
		if ((task->generateNarration || task->cleanupWavAfterExport) && SUCCEEDED(task->result) && !task->wavPath.empty())
		{
			DeleteFileW(task->wavPath.c_str());
			DeleteFileW(CaptionTimingsPath(task->wavPath).c_str());
		}
		task->totalElapsedMilliseconds = GetTickCount64() - totalStart;
		VideoGenerationTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, VideoCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
		{
			delete completedTask;
		}
		return 0;
	}

	bool RunVideoExportPreflight(HWND owner, const VideoGenerationTask& task, bool preview)
	{
		std::vector<std::wstring> errors;
		const auto requireFile = [&](const std::wstring& path, const wchar_t* description)
		{
			const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
				errors.push_back(std::wstring(description) + L" is missing or is not a file: " + (path.empty() ? L"(not selected)" : path));
		};
		requireFile(task.ffmpegExecutable, L"FFmpeg executable");
		for (size_t i = 0; i < task.scenes.size(); ++i)
			requireFile(task.scenes[i].path, (L"Scene " + std::to_wstring(i + 1)).c_str());
		if (!task.backgroundAudioPath.empty()) requireFile(task.backgroundAudioPath, L"Background music");
		for (size_t i = 0; i < task.additionalAudioTracks.size(); ++i)
			requireFile(task.additionalAudioTracks[i].path, (L"Additional audio track " + std::to_wstring(i + 1)).c_str());
		if (!task.customCaptionPath.empty()) requireFile(task.customCaptionPath, L"Custom captions");
		double audioDuration = 0.0;
		if (!task.generateNarration && (!FileMeetsMinimumSize(task.wavPath, 44) || !ReadWaveDuration(task.wavPath, audioDuration) ||
			!std::isfinite(audioDuration) || audioDuration <= 0.0))
			errors.push_back(L"The selected narration WAV is missing, unreadable, or has no duration: " + task.wavPath);
		const size_t slash = task.outputPath.find_last_of(L"\\/");
		const std::wstring outputDirectory = slash == std::wstring::npos ? L"." :
			(slash == 2 && task.outputPath.size() > 2 && task.outputPath[1] == L':'
				? task.outputPath.substr(0, 3) : task.outputPath.substr(0, slash));
		const DWORD directoryAttributes = GetFileAttributesW(outputDirectory.c_str());
		if (directoryAttributes == INVALID_FILE_ATTRIBUTES || (directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
			errors.push_back(L"The output folder does not exist: " + outputDirectory);
		if (!errors.empty())
		{
			std::wstring message = L"Fix these items before rendering:\r\n";
			for (const auto& error : errors) message += L"\r\n• " + error;
			MessageBoxW(owner, message.c_str(), L"Export preflight", MB_OK | MB_ICONERROR);
			return false;
		}
		ULARGE_INTEGER available{};
		if (!GetDiskFreeSpaceExW(outputDirectory.c_str(), &available, nullptr, nullptr))
		{
			const std::wstring message = L"Windows could not check free disk space for the output folder. Continue anyway?\r\n\r\n" +
				outputDirectory + L"\r\n\r\n" + HResultMessage(HRESULT_FROM_WIN32(GetLastError()));
			return MessageBoxW(owner, message.c_str(), L"Disk space could not be checked", MB_YESNO | MB_ICONWARNING) == IDYES;
		}
		const ULONGLONG reserveBytes = 512ULL * 1024 * 1024 + static_cast<ULONGLONG>(audioDuration * 8.0 * 1024 * 1024 / 60.0);
		if (available.QuadPart < reserveBytes)
		{
			const std::wstring message = L"The output drive has only " + std::to_wstring(available.QuadPart / (1024 * 1024)) +
				L" MB free. Export preflight recommends at least " + std::to_wstring(reserveBytes / (1024 * 1024)) +
				L" MB for this render. Free space or choose another output folder before continuing.";
			MessageBoxW(owner, message.c_str(), L"Not enough free disk space", MB_OK | MB_ICONERROR);
			return false;
		}
		return true;
	}

	void StartVideoGeneration(HWND owner, bool preview, const QueuedVideoExport* queuedExport,
		const std::wstring* scriptOverride = nullptr, bool verticalOutput = false, bool shortsHighlight = false)
	{
		if (g_videoGenerationRunning)
		{
			MessageBoxW(owner, L"Wait for the current video export to finish before starting another one.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if ((queuedExport ? queuedExport->ffmpegExecutable.empty() : g_ffmpegExecutable.empty()) ||
			(queuedExport ? queuedExport->scenes.empty() : g_videoScenes.empty()))
		{
			MessageBoxW(owner, L"Set up FFmpeg and choose at least one image or video scene before exporting.",
				L"Video setup needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const std::wstring sourceScript = queuedExport ? std::wstring() :
			(scriptOverride ? *scriptOverride : ReadCurrentScript());
		const bool hasScript = sourceScript.find_first_not_of(L" \t\r\n") != std::wstring::npos;
		const bool hasExistingAudio = queuedExport ? !queuedExport->wavPath.empty() :
			(!g_lastAudioPath.empty() && GetFileAttributesW(g_lastAudioPath.c_str()) != INVALID_FILE_ATTRIBUTES);
		const bool audioMatchesPodcast = g_lastAudioPodcastMode == g_podcastMode &&
			(!g_podcastMode || (g_lastAudioHostVoice == g_hostVoiceSelection && g_lastAudioGuestVoice == g_guestVoiceSelection &&
				g_lastAudioHostEngine == g_hostEngineSelection && g_lastAudioGuestEngine == g_guestEngineSelection));
		const bool generateNarration = !queuedExport && hasScript &&
			(!hasExistingAudio || sourceScript != g_lastNarration || !audioMatchesPodcast);
		if ((queuedExport && !hasExistingAudio) || (!hasExistingAudio && !generateNarration) ||
			(!hasScript && !hasExistingAudio))
		{
			MessageBoxW(owner, L"Enter a script in the editor. The video export will generate its narration automatically.",
				L"Script needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const int selectedEngine = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		const bool useKinyarwanda = selectedEngine == static_cast<int>(KinyarwandaEngineSelection);
		const bool useKokoro = IsKokoroSelection(selectedEngine);
		const bool useOpenVino = useKokoro && SelectedKokoroUsesOpenVino();
		const int openVinoModel = useOpenVino ? SelectedKokoroOpenVinoModel() : 1;
		const bool narrationEngineReady = g_podcastMode
			? (PodcastEngineReady(g_hostEngineSelection) && PodcastEngineReady(g_guestEngineSelection))
			: (useKinyarwanda ? KinyarwandaRuntimeReady()
				: (useKokoro ? KokoroRuntimeReady(useOpenVino, openVinoModel)
					: (!g_piperExecutable.empty() && !g_voiceModelPath.empty())));
		if (generateNarration && g_audioGenerationRunning)
		{
			MessageBoxW(owner, L"Audio is being generated now. This video needs new narration, so start it when the audio is ready.",
				L"Speech engine busy", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (!generateNarration && g_audioGenerationRunning &&
			SameFile(queuedExport ? queuedExport->wavPath : g_lastAudioPath, g_audioOutputPath))
		{
			MessageBoxW(owner, L"The narration WAV for this video is being rewritten now. Start the video when the audio is ready.",
				L"Narration not ready", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (generateNarration && !narrationEngineReady)
		{
			MessageBoxW(owner, L"Set up a speech engine and choose a voice before creating the video. Use Help to install the selected Kokoro or Kinyarwanda model, or set up Piper and choose a Piper voice.",
				L"Speech engine needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		int encoderChoice = IDYES;
		if (!queuedExport)
		{
			encoderChoice = MessageBoxW(owner,
				L"Yes: use Intel Quick Sync for faster rendering, with high-quality CPU fallback if unavailable.\nNo: use high-quality CPU encoding (slower).\nCancel: do not export.",
				L"Choose video encoding", MB_YESNOCANCEL | MB_ICONQUESTION);
			if (encoderChoice == IDCANCEL) return;
		}
		else
		{
			encoderChoice = g_queueUseHardware ? IDYES : IDNO;
		}
		std::wstring outputPath;
		if (preview)
		{
			wchar_t temporaryFolder[MAX_PATH]{};
			const DWORD length = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
			if (length == 0 || length >= ARRAYSIZE(temporaryFolder))
			{
				MessageBoxW(owner, L"The temporary folder could not be located for preview rendering.",
					L"Preview unavailable", MB_OK | MB_ICONERROR);
				return;
			}
			outputPath = std::wstring(temporaryFolder) + L"AudioMake-preview.mp4";
			DeleteFileW(outputPath.c_str());
		}
		else if (queuedExport)
		{
			outputPath = queuedExport->outputPath;
		}
		else if (!ChooseVideoPath(owner, outputPath))
		{
			return;
		}
		std::unique_ptr<VideoGenerationTask> task(new (std::nothrow) VideoGenerationTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start video export.", L"Could not create video", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		task->ffmpegExecutable = queuedExport ? queuedExport->ffmpegExecutable : g_ffmpegExecutable;
		task->generateNarration = generateNarration;
		task->narration = queuedExport ? queuedExport->narration : (hasScript ? sourceScript : g_lastNarration);
		task->speechText = generateNarration ? (g_podcastMode ? sourceScript : MakeSpokenText(sourceScript)) : L"";
		task->piperExecutable = g_piperExecutable;
		task->voiceModelPath = g_voiceModelPath;
		task->useKokoro = useKokoro;
		task->useKinyarwanda = useKinyarwanda;
		task->useOpenVino = useOpenVino;
		task->podcastMode = g_podcastMode;
		task->hostVoice = PodcastVoiceId(g_hostVoiceSelection);
		task->guestVoice = PodcastVoiceId(g_guestVoiceSelection);
		task->hostEngine = g_hostEngineSelection;
		task->guestEngine = g_guestEngineSelection;
		task->hostVoiceSelection = g_hostVoiceSelection;
		task->guestVoiceSelection = g_guestVoiceSelection;
		task->openVinoModel = openVinoModel;
		task->kokoroVoice = SelectedKokoroVoice();
		task->kokoroLanguageCode = SelectedKokoroLanguageCode();
		task->speechRate = static_cast<int>(SendMessageW(g_rateSlider, TBM_GETPOS, 0, 0));
		if (queuedExport)
		{
			task->wavPath = queuedExport->wavPath;
		}
		else if (generateNarration)
		{
			wchar_t temporaryFolder[MAX_PATH]{};
			wchar_t temporaryWav[MAX_PATH]{};
			const DWORD folderLength = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
			if (folderLength == 0 || folderLength >= ARRAYSIZE(temporaryFolder) ||
				GetTempFileNameW(temporaryFolder, L"AMN", 0, temporaryWav) == 0)
			{
				MessageBoxW(owner, L"Windows could not create a temporary file for the video narration.",
					L"Video setup failed", MB_OK | MB_ICONERROR);
				return;
			}
			std::wstring temporaryWavPath = temporaryWav;
			const size_t extensionPosition = temporaryWavPath.find_last_of(L'.');
			if (extensionPosition == std::wstring::npos)
			{
				DeleteFileW(temporaryWav);
				MessageBoxW(owner, L"Windows returned an invalid temporary filename for the video narration.",
					L"Video setup failed", MB_OK | MB_ICONERROR);
				return;
			}
			temporaryWavPath.resize(extensionPosition);
			temporaryWavPath += L".wav";
			if (!MoveFileW(temporaryWav, temporaryWavPath.c_str()))
			{
				const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
				DeleteFileW(temporaryWav);
				MessageBoxW(owner, (L"Windows could not prepare the temporary narration WAV.\n\n" + HResultMessage(error)).c_str(),
					L"Video setup failed", MB_OK | MB_ICONERROR);
				return;
			}
			task->wavPath = std::move(temporaryWavPath);
			DeleteFileW(task->wavPath.c_str());
		}
		else
		{
			task->wavPath = g_lastAudioPath;
		}
		task->scenes = queuedExport ? queuedExport->scenes : g_videoScenes;
		task->sceneTimingWeights = queuedExport ? queuedExport->sceneTimingWeights : g_sceneTimingWeights;
		task->backgroundAudioPath = queuedExport ? queuedExport->backgroundAudioPath : g_backgroundAudioPath;
		task->additionalAudioTracks = queuedExport ? queuedExport->additionalAudioTracks : g_additionalAudioTracks;
		task->titleText = queuedExport ? queuedExport->titleText : g_titleText;
		task->customCaptionPath = queuedExport ? queuedExport->customCaptionPath : g_customCaptionPath;
		task->transition = queuedExport ? queuedExport->transition : g_videoTransition;
		task->transitionsEnabled = queuedExport ? queuedExport->transitionsEnabled : g_videoTransitionsEnabled;
		task->captionFontSize = queuedExport ? queuedExport->captionFontSize : g_captionFontSize;
		task->captionMarginV = queuedExport ? queuedExport->captionMarginV : g_captionMarginV;
		task->captionColor = queuedExport ? queuedExport->captionColor : g_captionColor;
		task->videoFormat = verticalOutput ? 1 : (queuedExport ? queuedExport->videoFormat : g_videoFormat);
		task->shortsHighlight = shortsHighlight;
		task->forceCaptionAlignment = verticalOutput;
		task->musicVolume = queuedExport ? queuedExport->musicVolume : g_musicVolume;
		task->normalizeAudio = queuedExport ? queuedExport->normalizeAudio : g_normalizeAudio;
		task->fadeMusic = queuedExport ? queuedExport->fadeMusic : g_fadeMusic;
		task->outputPath = std::move(outputPath);
		task->preferHardwareEncoder = encoderChoice == IDYES;
		task->preview = preview;
		task->previewDurationSeconds = (std::clamp)(static_cast<double>(task->scenes.size()) * 4.0, 30.0, 90.0);
		task->cleanupWavAfterExport = queuedExport ? queuedExport->cleanupWavAfterExport : false;
		if (!RunVideoExportPreflight(owner, *task, preview))
		{
			if (task->generateNarration && !task->wavPath.empty()) DeleteFileW(task->wavPath.c_str());
			return;
		}
		g_videoCancel.Reset();
		g_videoStartedAt = CurrentFileTime();
		g_videoGenerationRunning = true;
		g_videoNarrationGeneration = generateNarration;
		g_videoWavPath = task->wavPath;
		g_videoStatus.clear();
		if (generateNarration) StartAudioProgress(owner);
		if (generateNarration && useKokoro && !g_podcastMode)
		{
			g_kokoroProgressCurrent = 0;
			g_kokoroProgressTotal = 0;
			g_audioGenerationUsesKokoro = true;
			g_audioGenerationUsesOpenVino = useOpenVino;
		}
		// Only speech generation locks the script and voice controls
		if (generateNarration)
		{
			EnableWindow(g_speechEngineCombo, FALSE);
			EnableWindow(g_editor, FALSE);
			EnableWindow(g_rateSlider, FALSE);
		}
		UpdateCharacterCount();
		const wchar_t* formatName = task->videoFormat == 1 ? L"1080x1920 Shorts" :
			(task->videoFormat == 2 ? L"1080x1080 square" : L"1920x1080 landscape");
		SetStatus(generateNarration
			? (useOpenVino ? L"Preparing narration with OpenVINO..." : (useKokoro ? L"Preparing narration with Kokoro..." : L"Preparing narration with Piper..."))
			: (preview ? L"Rendering 30-second preview with captions and audio..."
			: (task->preferHardwareEncoder
				? (std::wstring(L"Rendering ") + formatName + L" video with Quick Sync and captions...").c_str()
				: (std::wstring(L"Rendering ") + formatName + L" video with CPU encoding and captions...").c_str())));

		// Generate unique task ID for tracking
		task->taskId = GenerateTaskId();

		// Use parallel queue if enabled, otherwise use direct thread
		if (g_parallelProcessingEnabled)
		{
			EncodingTask queueTask;
			queueTask.taskId = task->taskId;
			queueTask.type = TaskType::Video;
			queueTask.taskPointer = task.get();
			queueTask.priority = generateNarration ? 10 : (preview ? 5 : 8); // Higher priority for narration
			EnqueueEncodingTask(queueTask);
			task.release(); // Queue now owns the task
		}
		else
		{
			// Fallback to direct CreateThread for sequential execution
			HANDLE worker = CreateThread(nullptr, 0, GenerateVideoWorker, task.get(), 0, nullptr);
			if (!worker)
			{
				const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
				g_videoGenerationRunning = false;
				g_videoWavPath.clear();
				if (g_videoNarrationGeneration)
				{
					g_videoNarrationGeneration = false;
					g_audioGenerationUsesKokoro = false;
					g_audioGenerationUsesOpenVino = false;
					StopAudioProgress(owner);
				}
				if (task->generateNarration && !task->wavPath.empty()) DeleteFileW(task->wavPath.c_str());
				EnableWindow(g_speechEngineCombo, !g_audioGenerationRunning);
				EnableWindow(g_editor, TRUE);
				EnableWindow(g_rateSlider, TRUE);
				UpdateCharacterCount();
				SetStatus(L"Could not start video export.");
				MessageBoxW(owner, HResultMessage(error).c_str(), L"Could not create video", MB_OK | MB_ICONERROR);
				return;
			}
			task.release();
			CloseHandle(worker);
		}
	}

	void AddVideoExportToQueue(HWND owner)
	{
		if (g_lastAudioPath.empty() || g_videoScenes.empty())
		{
			MessageBoxW(owner, L"The export queue uses saved WAV files. To create a video directly from your script without a separate audio step, use Create MP4 instead.",
				L"Export not ready", MB_OK | MB_ICONINFORMATION);
			return;
		}
		std::wstring outputPath;
		if (!ChooseVideoPath(owner, outputPath)) return;
		QueuedVideoExport item;
		item.outputPath = std::move(outputPath);
		item.ffmpegExecutable = g_ffmpegExecutable;
		item.wavPath = g_lastAudioPath;
		item.narration = g_lastNarration;
		item.scenes = g_videoScenes;
		item.sceneTimingWeights = g_sceneTimingWeights;
		item.backgroundAudioPath = g_backgroundAudioPath;
		item.additionalAudioTracks = g_additionalAudioTracks;
		item.titleText = g_titleText;
		item.customCaptionPath = g_customCaptionPath;
		item.transition = g_videoTransition;
		item.transitionsEnabled = g_videoTransitionsEnabled;
		item.captionFontSize = g_captionFontSize;
		item.captionMarginV = g_captionMarginV;
		item.captionColor = g_captionColor;
		item.videoFormat = g_videoFormat;
		item.musicVolume = g_musicVolume;
		item.normalizeAudio = g_normalizeAudio;
		item.fadeMusic = g_fadeMusic;
		g_exportQueue.push_back(std::move(item));
		SetStatus((L"Queued " + std::to_wstring(g_exportQueue.size()) + L" video export(s). Use Help → Start queued exports when ready.").c_str());
	}

	void StartNextQueuedExport(HWND owner)
	{
		if (!g_exportQueueRunning || g_videoGenerationRunning) return;
		if (g_exportQueueIndex >= g_exportQueue.size())
		{
			g_exportQueueRunning = false;
			g_exportQueue.clear();
			g_exportQueueIndex = 0;
			SetStatus(L"All queued video exports are complete.");
			MessageBoxW(owner, L"All queued video exports are complete.", L"Export queue complete", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const QueuedVideoExport& queuedExport = g_exportQueue[g_exportQueueIndex++];
		StartVideoGeneration(owner, false, &queuedExport);
		if (!g_videoGenerationRunning)
		{
			g_exportQueueRunning = false;
			SetStatus(L"The export queue stopped because the next video could not be started.");
		}
	}

	void StartQueuedExports(HWND owner)
	{
		if (g_exportQueue.empty())
		{
			MessageBoxW(owner, L"Add one or more video exports to the queue first.", L"Export queue is empty", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (g_exportQueueRunning || g_videoGenerationRunning) return;
		const int choice = MessageBoxW(owner,
			L"Yes: use Intel Quick Sync with CPU fallback.\nNo: use CPU encoding.\nCancel: keep the queue unchanged.",
			L"Start export queue", MB_YESNOCANCEL | MB_ICONQUESTION);
		if (choice == IDCANCEL) return;
		g_queueUseHardware = choice == IDYES;
		g_exportQueueRunning = true;
		g_exportQueueIndex = 0;
		StartNextQueuedExport(owner);
	}

	void GenerateYouTubeVideo(HWND owner)
	{
		StartVideoGeneration(owner, false, nullptr);
	}

	void GenerateVerticalVideo(HWND owner)
	{
		const std::wstring script = ReadCurrentScript();
		if (script.empty())
		{
			MessageBoxW(owner, L"Enter a script before creating a vertical video.", L"Script needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (MessageBoxW(owner, L"Create a 9:16 vertical video using the full script? YouTube Shorts are limited to 3 minutes, so a longer narration will be vertical but may not qualify as a Short.",
			L"Full-narration vertical video", MB_YESNO | MB_ICONQUESTION) != IDYES)
		{
			return;
		}
		StartVideoGeneration(owner, false, nullptr, &script, true, false);
	}

	void GenerateShortHighlight(HWND owner)
	{
		DWORD selectionStart = 0;
		DWORD selectionEnd = 0;
		SendMessageW(g_editor, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&selectionEnd));
		if (selectionEnd <= selectionStart)
		{
			MessageBoxW(owner, L"Select the passage you want to use as your Short in the script editor, then choose this command again.",
				L"Select a highlight", MB_OK | MB_ICONINFORMATION);
			SetFocus(g_editor);
			return;
		}
		const std::wstring script = ReadCurrentScript();
		if (selectionEnd > script.size())
		{
			MessageBoxW(owner, L"The selected passage could not be read. Select it again and retry.",
				L"Selection unavailable", MB_OK | MB_ICONERROR);
			return;
		}
		const std::wstring highlight = script.substr(selectionStart, selectionEnd - selectionStart);
		if (highlight.find_first_not_of(L" \t\r\n") == std::wstring::npos)
		{
			MessageBoxW(owner, L"Select some non-empty text for the Short.", L"Select a highlight", MB_OK | MB_ICONINFORMATION);
			return;
		}
		StartVideoGeneration(owner, false, nullptr, &highlight, true, true);
	}

	void PreviewYouTubeVideo(HWND owner)
	{
		StartVideoGeneration(owner, true, nullptr);
	}

	void CompleteVideoGeneration(VideoGenerationTask* task)
	{
		std::unique_ptr<VideoGenerationTask> completedTask(task);
		g_videoGenerationRunning = false;
		g_videoWavPath.clear();
		g_videoStatus.clear();
		// Still set only when speech generation failed
		if (g_videoNarrationGeneration)
		{
			g_videoNarrationGeneration = false;
			g_audioGenerationUsesKokoro = false;
			g_audioGenerationUsesOpenVino = false;
			StopAudioProgress(task->owner);
		}
		EnableWindow(g_speechEngineCombo, !g_audioGenerationRunning);
		EnableWindow(g_editor, TRUE);
		EnableWindow(g_rateSlider, TRUE);
		UpdateCharacterCount();
		if (task->result == CancelledResult && g_videoCancel.Requested())
		{
			DeleteIfWrittenSince(task->outputPath, g_videoStartedAt);
			for (const wchar_t* suffix : { L".filtergraph.txt", L".ffmpeg.log", L".ffmpeg-qsv.log" })
				DeleteIfWrittenSince(task->outputPath + suffix, g_videoStartedAt);
			if ((task->generateNarration || task->cleanupWavAfterExport) && !task->wavPath.empty())
			{
				DeleteFileW(task->wavPath.c_str());
				DeleteFileW(CaptionTimingsPath(task->wavPath).c_str());
			}
			const bool queueStopped = g_exportQueueRunning;
			g_exportQueueRunning = false;
			SetStatus(queueStopped ? L"Video export cancelled. The export queue is stopped." : L"Video export cancelled.");
			return;
		}
		if (FAILED(task->result))
		{
			wchar_t code[32]{};
			swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(task->result));
			const std::wstring detail = L"Video export failed.\n\n" +
				(task->errorMessage.empty() ? HResultMessage(task->result) : task->errorMessage) + L"\nError: " + code;
			SetStatus(L"Video export failed. Diagnostic logs were retained beside the output file.");
			const bool wavCanBeRetried = !task->wavPath.empty() && FileMeetsMinimumSize(task->wavPath, 44);
			if (wavCanBeRetried && task->renderElapsedMilliseconds > 0 &&
				MessageBoxW(task->owner, (detail + L"\n\nRetry this render using CPU encoding? Your narration and current export settings will be reused.").c_str(),
					L"Could not create video", MB_YESNO | MB_ICONERROR) == IDYES)
			{
				QueuedVideoExport retry;
				retry.outputPath = task->outputPath;
				retry.ffmpegExecutable = task->ffmpegExecutable;
				retry.wavPath = task->wavPath;
				retry.narration = task->narration;
				retry.scenes = task->scenes;
				retry.sceneTimingWeights = task->sceneTimingWeights;
				retry.backgroundAudioPath = task->backgroundAudioPath;
				retry.additionalAudioTracks = task->additionalAudioTracks;
				retry.titleText = task->titleText;
				retry.customCaptionPath = task->customCaptionPath;
				retry.transition = task->transition;
				retry.transitionsEnabled = task->transitionsEnabled;
				retry.captionFontSize = task->captionFontSize;
				retry.captionMarginV = task->captionMarginV;
				retry.captionColor = task->captionColor;
				retry.videoFormat = task->videoFormat;
				retry.musicVolume = task->musicVolume;
				retry.normalizeAudio = task->normalizeAudio;
				retry.fadeMusic = task->fadeMusic;
				retry.cleanupWavAfterExport = task->generateNarration || task->cleanupWavAfterExport;
				g_queueUseHardware = false;
				StartVideoGeneration(task->owner, task->preview, &retry);
				if (!g_videoGenerationRunning && g_exportQueueRunning) StartNextQueuedExport(task->owner);
				return;
			}
			// Without the CPU retry question above, the reason would never be shown
			if (!(wavCanBeRetried && task->renderElapsedMilliseconds > 0))
				MessageBoxW(task->owner, detail.c_str(), L"Could not create video", MB_OK | MB_ICONERROR);
			if (g_exportQueueRunning) StartNextQueuedExport(task->owner);
			return;
		}
		if (task->preview)
		{
			SetStatus(L"Storyboard preview ready. Opening it in your default video player...");
			if (reinterpret_cast<INT_PTR>(ShellExecuteW(task->owner, L"open", task->outputPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
			{
				const std::wstring message = L"The preview was rendered, but Windows could not open it. You can play it here:\n\n" + task->outputPath;
				MessageBoxW(task->owner, message.c_str(), L"Preview ready", MB_OK | MB_ICONWARNING);
			}
			return;
		}
		const std::wstring elapsed = FormatRemainingTime(static_cast<double>(task->totalElapsedMilliseconds) / 1000.0);
		std::wstring completionStatus = task->usedHardwareEncoder
			? L"Video export complete with Quick Sync GPU in "
			: (task->usedCpuFallback
				? L"Video export complete with CPU fallback in "
				: L"Video export complete with CPU encoding in ");
		completionStatus += elapsed + L". Check .credits.txt before publishing.";
		SetStatus(completionStatus.c_str());
		const wchar_t* formatName = task->videoFormat == 1
			? (task->shortsHighlight ? L"1080x1920 YouTube Short" : L"1080x1920 vertical video")
			: (task->videoFormat == 2 ? L"1080x1080 square" : L"1920x1080 landscape");
		const std::wstring captionTime = task->whisperWasSkipped ? L"skipped (captions already existed)" :
			FormatRemainingTime(static_cast<double>(task->whisperElapsedMilliseconds) / 1000.0);
		g_lastVideoPath = task->outputPath;
		SaveSettings(task->owner);
		std::wstring completion = L"Your " + std::wstring(formatName) + L" MP4, speech-timed .srt captions, YouTube chapters/metadata, and thumbnail were saved.\n\n"
			+ L"Chapter list: " + task->outputPath + L".chapters.txt\nYouTube title and description: " + task->outputPath + L".youtube.txt\n\n"
			+ (task->generateNarration ? L"Narration was generated automatically from your script; its temporary WAV was cleaned up.\n\n" : L"")
			+ L"Stage times — captions: " + captionTime +
			L"; video render: " + FormatRemainingTime(static_cast<double>(task->renderElapsedMilliseconds) / 1000.0) +
			L"; package/thumbnail: " + FormatRemainingTime(static_cast<double>(task->packageElapsedMilliseconds) / 1000.0) + L".\n"
			L"Total export time: " + FormatRemainingTime(static_cast<double>(task->totalElapsedMilliseconds) / 1000.0) + L".\n\n"
			L"Captions are generated automatically; review their timing, names and numbers. Also review the title/description and media credits before publishing.";
		if (!task->packageWarning.empty())
		{
			completion += L"\n\n" + task->packageWarning;
		}
		MessageBoxW(task->owner, completion.c_str(), L"Video ready", MB_OK |
			(task->packageWarning.empty() ? MB_ICONINFORMATION : MB_ICONWARNING));
		if (g_exportQueueRunning) StartNextQueuedExport(task->owner);
	}

	struct KokoroCpuFallbackPrompt
	{
		bool accepted = false;
	};

	struct SongGenerationTask
	{
		HWND owner = nullptr;
		std::wstring executable;
		std::wstring description;
		std::wstring lyrics;
		std::wstring outputPath;
		std::wstring failedStep;
		std::wstring errorDetail;
		int durationSeconds = 180;
		HRESULT result = E_FAIL;
	};

	struct AudioGenerationTask
	{
		std::wstring taskId;  // Unique task identifier for parallel queue tracking
		HWND owner = nullptr;
		int openVinoModel = 1;
		std::wstring text;
		std::wstring chapterScript;
		std::wstring outputPath;
		std::wstring executable;
		std::wstring modelPath;
		std::wstring failedStep;
		std::wstring errorDetail;
		std::wstring kokoroVoice;
		std::wstring kokoroLanguageCode;
		std::wstring hostVoice;
		std::wstring guestVoice;
		DWORD hostVoiceSelection = 0;
		DWORD guestVoiceSelection = 3;
		DWORD hostEngine = 1;
		DWORD guestEngine = 1;
		int rate = 0;
		bool podcastMode = false;
		bool songLyrics = false;
		bool useKokoro = false;
		bool useKinyarwanda = false;
		bool useOpenVino = false;
		HRESULT result = E_FAIL;
	};

	DWORD WINAPI GenerateAudioWorker(void* parameter);

	// Queue worker: one thread per task type. GenerateVideoWorker and GenerateAudioWorker
	// do the work, post the completion message and take ownership of the task.
	DWORD WINAPI EncodingQueueWorker(void* parameter)
	{
		const TaskType type = static_cast<TaskType>(reinterpret_cast<INT_PTR>(parameter));
		EncodingTask task;
		while (GetNextEncodingTask(type, task))
		{
			if (type == TaskType::Video)
			{
				GenerateVideoWorker(task.taskPointer);
			}
			else
			{
				GenerateAudioWorker(task.taskPointer);
			}
			CompleteEncodingTask(task.taskId);
		}
		return 0;
	}

	HRESULT RunKokoro(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		const std::wstring& voice, int rate, std::wstring& failedStep, std::wstring& errorDetail,
		bool useCpu, bool useOpenVino, int openVinoModel, bool podcastMode,
		const std::wstring& hostVoice, const std::wstring& guestVoice, const std::wstring& langCode)
	{
		DeleteFileW(CaptionTimingsPath(outputPath).c_str());
		const std::wstring folder = GetKokoroDirectory();
		const std::wstring python = folder + (useOpenVino ? L"\\python-openvino\\python.exe" : L"\\python\\python.exe");
		const std::wstring workerPath = folder + L"\\KokoroWorker.py";
		const std::wstring modelPath = useOpenVino
			? GetKokoroOpenVinoModelDirectory(folder, openVinoModel)
			: folder + L"\\kokoro-v1.0.fp16.onnx";
		const std::wstring voicesPath = folder + L"\\voices-v1.0.bin";
		if (folder.empty() || !KokoroRuntimeReady(useOpenVino, openVinoModel))
		{
			failedStep = useOpenVino ? L"Checking the Kokoro OpenVINO app-local installation" : L"Checking the Kokoro DirectML app-local installation";
			return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		}
		if (!WriteEmbeddedKokoroWorker(workerPath))
		{
			failedStep = L"Preparing the Kokoro worker";
			return HRESULT_FROM_WIN32(GetLastError());
		}
		if (!useCpu && !useOpenVino &&
			GetFileAttributesW((folder + L"\\python\\Lib\\site-packages\\onnx\\__init__.py").c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			// The worker needs it to rewrite the model for DirectML. Installs from before this lack it.
			// A failure here is not fatal: the GPU attempt then uses the original model.
			const std::wstring logPath = folder + L"\\onnx-install.log";
			std::wstring installDetail;
			RunKokoroPython(owner, python, L"-m pip install --disable-pip-version-check --no-warn-script-location " +
				QuoteWindowsArgument(L"onnx==1.17.0"), folder, logPath,
				L"Adding a one-time GPU support library for Kokoro...", installDetail);
			DeleteFileW(logPath.c_str());
			if (TaskCancelled()) return CancelledResult;
		}
		const std::string utf8Text = ToUtf8(text);
		if (utf8Text.empty())
		{
			failedStep = L"Converting the script to UTF-8";
			return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
		}
		const double speed = 1.0 + static_cast<double>(rate) * 0.1;
		wchar_t speedText[32]{};
		swprintf_s(speedText, L"%.1f", speed);
		const std::wstring commandLine = QuoteWindowsArgument(python) + L" " + QuoteWindowsArgument(workerPath) +
			L" --model " + QuoteWindowsArgument(modelPath) + L" --voices " + QuoteWindowsArgument(voicesPath) +
			L" --output " + QuoteWindowsArgument(outputPath) + L" --voice " + QuoteWindowsArgument(voice) +
			L" --speed " + speedText + L" --lang " + QuoteWindowsArgument(langCode) +
			(useCpu ? L" --cpu" : L"") + (useOpenVino ? L" --openvino" : L"") +
			(podcastMode ? L" --podcast --host-voice " + QuoteWindowsArgument(hostVoice) +
				L" --guest-voice " + QuoteWindowsArgument(guestVoice) : L"");
		std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
		mutableCommand.push_back(L'\0');
		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE childInput = nullptr;
		HANDLE parentInput = nullptr;
		HANDLE parentOutput = nullptr;
		HANDLE childOutput = nullptr;
		if (!CreatePipe(&childInput, &parentInput, &security, 0) ||
			!CreatePipe(&parentOutput, &childOutput, &security, 0))
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			if (childInput) CloseHandle(childInput);
			if (parentInput) CloseHandle(parentInput);
			if (parentOutput) CloseHandle(parentOutput);
			if (childOutput) CloseHandle(childOutput);
			failedStep = L"Creating the Kokoro worker pipes";
			return error;
		}
		SetHandleInformation(parentInput, HANDLE_FLAG_INHERIT, 0);
		SetHandleInformation(parentOutput, HANDLE_FLAG_INHERIT, 0);
		const std::wstring logPath = outputPath + L".kokoro.log";
		HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (errorLog == INVALID_HANDLE_VALUE)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(childInput);
			CloseHandle(parentInput);
			CloseHandle(parentOutput);
			CloseHandle(childOutput);
			failedStep = L"Creating the Kokoro diagnostic log";
			return error;
		}
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = childInput;
		startup.hStdOutput = childOutput;
		startup.hStdError = errorLog;
		PROCESS_INFORMATION process{};
		failedStep = useOpenVino ? L"Starting the Kokoro OpenVINO GPU worker" : L"Starting the Kokoro DirectML worker";
		const BOOL created = StartProcess(python.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS,
			folder.c_str(), &startup, &process);
		CloseHandle(childInput);
		CloseHandle(childOutput);
		CloseHandle(errorLog);
		if (!created)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			CloseHandle(parentInput);
			CloseHandle(parentOutput);
			DeleteFileW(logPath.c_str());
			return error;
		}

		failedStep = L"Sending text to Kokoro";
		const char* input = utf8Text.data();
		size_t remaining = utf8Text.size();
		HRESULT result = S_OK;
		while (remaining > 0)
		{
			const DWORD chunkSize = static_cast<DWORD>((std::min)(remaining, static_cast<size_t>(MAXDWORD)));
			DWORD written = 0;
			if (!WriteFile(parentInput, input, chunkSize, &written, nullptr) || written == 0)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
			input += written;
			remaining -= written;
		}
		CloseHandle(parentInput);

		failedStep = useCpu ? (useOpenVino ? L"Generating speech with Kokoro and OpenVINO CPU" : L"Generating speech with Kokoro on CPU") :
			(useOpenVino ? L"Generating speech with Kokoro and OpenVINO GPU" : L"Generating speech with Kokoro and DirectML");
		std::string pending;
		bool processExited = false;
		while (!processExited)
		{
			DWORD available = 0;
			if (PeekNamedPipe(parentOutput, nullptr, 0, nullptr, &available, nullptr))
			{
				while (available > 0)
				{
					char buffer[4096]{};
					DWORD bytesRead = 0;
					const DWORD amount = (std::min)(available, static_cast<DWORD>(sizeof(buffer)));
					if (!ReadFile(parentOutput, buffer, amount, &bytesRead, nullptr) || bytesRead == 0)
					{
						break;
					}
					pending.append(buffer, bytesRead);
					available -= bytesRead;
					size_t newline = pending.find('\n');
					while (newline != std::string::npos)
					{
					const std::string line = pending.substr(0, newline);
					int current = 0;
					int total = 0;
					if (sscanf_s(line.c_str(), "PROGRESS %d %d", &current, &total) == 2 && total > 0)
					{
						PostMessageW(owner, KokoroProgressMessage, static_cast<WPARAM>(current), static_cast<LPARAM>(total));
					}
					else if (line == "GPU_FAILED")
					{
						PostMessageW(owner, AudioStatusMessage, 0,
							reinterpret_cast<LPARAM>(useOpenVino
								? L"Kokoro OpenVINO GPU inference failed; awaiting your choice to retry on CPU..."
								: L"Kokoro DirectML GPU inference failed; awaiting your choice to retry on CPU..."));
					}
					pending.erase(0, newline + 1);
					newline = pending.find('\n');
					}
				}
			}
			else if (GetLastError() != ERROR_BROKEN_PIPE)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
			const DWORD waitResult = WaitForSingleObject(process.hProcess, 50);
			if (waitResult == WAIT_OBJECT_0)
			{
				DWORD remainingBytes = 0;
				if (!PeekNamedPipe(parentOutput, nullptr, 0, nullptr, &remainingBytes, nullptr) || remainingBytes == 0)
				{
					processExited = true;
				}
			}
			else if (waitResult == WAIT_FAILED)
			{
				result = HRESULT_FROM_WIN32(GetLastError());
				break;
			}
		}
		DWORD exitCode = 0;
		if (SUCCEEDED(result) && !GetExitCodeProcess(process.hProcess, &exitCode))
		{
			result = HRESULT_FROM_WIN32(GetLastError());
		}
		const bool gpuFailed = SUCCEEDED(result) && exitCode == 10 && !useCpu;
		if (SUCCEEDED(result) && exitCode != 0 && !gpuFailed)
		{
			result = HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
		}
		CloseHandle(parentOutput);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (FAILED(result) || gpuFailed)
		{
			errorDetail = ReadUtf8File(logPath);
		}
		DeleteFileW(logPath.c_str());
		if (TaskCancelled()) return CancelledResult;
		if (gpuFailed)
		{
			// Keep the reason: fixing the GPU is a much bigger speed-up than the CPU fallback
			std::ofstream gpuLog(GetKokoroDirectory() + L"\\last-gpu-error.txt", std::ios::binary | std::ios::trunc);
			const std::string gpuReason = ToUtf8(errorDetail);
			gpuLog.write(gpuReason.data(), static_cast<std::streamsize>(gpuReason.size()));
			KokoroCpuFallbackPrompt prompt;
			SendMessageW(owner, KokoroCpuFallbackPromptMessage, static_cast<WPARAM>(useOpenVino), reinterpret_cast<LPARAM>(&prompt));
			if (!prompt.accepted)
			{
				failedStep = useOpenVino ? L"Kokoro OpenVINO GPU inference failed" : L"Kokoro DirectML GPU inference failed";
				return HRESULT_FROM_WIN32(ERROR_CANCELLED);
			}
			PostMessageW(owner, AudioStatusMessage, 0,
					reinterpret_cast<LPARAM>(L"Retrying Kokoro speech generation on CPU; this may take longer..."));
				return RunKokoro(owner, text, outputPath, voice, rate, failedStep, errorDetail, true, useOpenVino, openVinoModel,
					podcastMode, hostVoice, guestVoice, langCode);
		}
		if (SUCCEEDED(result) && !FileMeetsMinimumSize(outputPath, 44))
		{
			failedStep = L"Checking the Kokoro WAV output";
			result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		return result;
	}

	HRESULT RunKinyarwanda(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		int rate, std::wstring& failedStep, std::wstring& errorDetail)
	{
		DeleteFileW(CaptionTimingsPath(outputPath).c_str());
		const std::wstring folder = GetKinyarwandaDirectory();
		const std::wstring modelFolder = folder + L"\\model";
		const std::wstring python = folder + L"\\python\\python.exe";
		const std::wstring workerPath = folder + L"\\KinyarwandaWorker.py";
		if (folder.empty() || !KinyarwandaRuntimeReady())
		{
			failedStep = L"Checking the Kinyarwanda MMS app-local installation";
			return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
		}
		if (!WriteEmbeddedKinyarwandaWorker(workerPath))
		{
			failedStep = L"Preparing the Kinyarwanda worker";
			return HRESULT_FROM_WIN32(GetLastError());
		}
		const std::string utf8Text = ToUtf8(text);
		if (utf8Text.empty())
		{
			failedStep = L"Converting Kinyarwanda text to UTF-8";
			return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
		}
		const std::wstring textPath = outputPath + L".kinyarwanda-input.txt";
		std::ofstream textFile(textPath, std::ios::binary | std::ios::trunc);
		if (!textFile || !textFile.write(utf8Text.data(), static_cast<std::streamsize>(utf8Text.size())))
		{
			failedStep = L"Preparing the Kinyarwanda input text";
			return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
		}
		textFile.close();
		wchar_t speed[32]{};
		swprintf_s(speed, L"%.1f", 1.0 + static_cast<double>(rate) * 0.1);
		const std::wstring command = QuoteWindowsArgument(workerPath) + L" --model " + QuoteWindowsArgument(modelFolder) +
			L" --text-file " + QuoteWindowsArgument(textPath) + L" --output " + QuoteWindowsArgument(outputPath) + L" --speed " + speed;
		failedStep = L"Generating Kinyarwanda speech on the CPU";
		const HRESULT result = RunKokoroPython(owner, python, command, folder, outputPath + L".kinyarwanda.log",
			L"Generating speech with Kinyarwanda MMS on CPU...", errorDetail);
		DeleteFileW(textPath.c_str());
		if (SUCCEEDED(result) && !FileMeetsMinimumSize(outputPath, 44))
		{
			failedStep = L"Checking the Kinyarwanda WAV output";
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		return result;
	}

	HRESULT RunPodcastSpeech(HWND owner, const std::wstring& text, const std::wstring& outputPath,
		const std::wstring& piperExecutable, const std::wstring& voiceModelPath, int rate,
		DWORD hostEngine, DWORD guestEngine, DWORD hostVoice, DWORD guestVoice,
		std::wstring& failedStep, std::wstring& errorDetail)
	{
		DeleteFileW(CaptionTimingsPath(outputPath).c_str());
		std::vector<PodcastSegment> segments;
		if (!ParsePodcastSegments(text, segments, errorDetail))
		{
			failedStep = L"Reading the podcast speaker labels";
			return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		std::vector<std::vector<short>> turns;
		std::vector<DWORD> pausesAfterFrames;
		std::vector<CaptionCue> podcastCues;
		bool everyTurnTimed = true;
		double turnStart = 0.0;
		turns.reserve(segments.size());
		pausesAfterFrames.reserve(segments.size());
		wchar_t temporaryFolder[MAX_PATH]{};
		const DWORD folderLength = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
		if (folderLength == 0 || folderLength >= ARRAYSIZE(temporaryFolder))
		{
			failedStep = L"Finding a temporary folder for podcast turns";
			return HRESULT_FROM_WIN32(GetLastError());
		}
		for (size_t index = 0; index < segments.size(); ++index)
		{
			if (TaskCancelled()) return CancelledResult;
			wchar_t temporaryFile[MAX_PATH]{};
			if (!GetTempFileNameW(temporaryFolder, L"AMP", 0, temporaryFile))
			{
				failedStep = L"Creating a temporary WAV for a podcast turn";
				return HRESULT_FROM_WIN32(GetLastError());
			}
			std::wstring segmentPath = temporaryFile;
			DeleteFileW(temporaryFile);
			const size_t dot = segmentPath.find_last_of(L'.');
			if (dot == std::wstring::npos)
			{
				failedStep = L"Preparing a temporary WAV filename";
				return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
			}
			segmentPath.resize(dot);
			segmentPath += L".wav";
			const DWORD engine = segments[index].host ? hostEngine : guestEngine;
			const DWORD voice = segments[index].host ? hostVoice : guestVoice;
			HRESULT result = E_FAIL;
			if (engine == 0)
			{
				result = RunPiper(owner, piperExecutable, voiceModelPath, segments[index].text,
					segmentPath, rate, failedStep, errorDetail);
			}
			else
			{
				const bool useOpenVino = engine >= 2;
				const int model = engine == 3 ? 2 : 1;
				const wchar_t* voiceId = PodcastVoiceId(voice);
				result = RunKokoro(owner, segments[index].text, segmentPath, voiceId,
					rate, failedStep, errorDetail, false, useOpenVino, model, false,
					L"af_sarah", L"am_michael", LanguageCodeFromVoiceId(voiceId));
			}
			if (SUCCEEDED(result))
			{
				std::vector<short> audio;
				if (!ReadPcmWave(segmentPath, audio))
				{
					failedStep = L"Reading a generated podcast WAV turn";
					result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
				}
				else
				{
					const std::vector<CaptionCue> cues = ReadCaptionTimings(CaptionTimingsPath(segmentPath));
					everyTurnTimed = everyTurnTimed && !cues.empty();
					for (const CaptionCue& cue : cues)
						podcastCues.push_back({ cue.start + turnStart, cue.end + turnStart, cue.text });
					turnStart += (audio.size() + segments[index].pauseAfterFrames) / 24000.0;
					turns.push_back(std::move(audio));
					pausesAfterFrames.push_back(segments[index].pauseAfterFrames);
				}
			}
			DeleteFileW(segmentPath.c_str());
			DeleteFileW(CaptionTimingsPath(segmentPath).c_str());
			if (FAILED(result)) return result;
		}
		failedStep = L"Combining the podcast speaker turns into a WAV file";
		if (!WritePodcastWave(outputPath, turns, pausesAfterFrames))
			return HRESULT_FROM_WIN32(GetLastError() == ERROR_SUCCESS ? ERROR_WRITE_FAULT : GetLastError());
		// The last turn has no pause after it. Turns made with Piper have no timings, so Whisper is used then.
		if (everyTurnTimed && !podcastCues.empty())
		{
			const std::string srt = FormatCaptions(podcastCues);
			std::ofstream captions(CaptionTimingsPath(outputPath), std::ios::binary | std::ios::trunc);
			captions.write(srt.data(), static_cast<std::streamsize>(srt.size()));
		}
		return S_OK;
	}

	HRESULT WriteTemporaryLyrics(const std::wstring& lyrics, std::wstring& path)
	{
		wchar_t temporaryFolder[MAX_PATH]{};
		const DWORD folderLength = GetTempPathW(ARRAYSIZE(temporaryFolder), temporaryFolder);
		if (folderLength == 0 || folderLength >= ARRAYSIZE(temporaryFolder))
			return HRESULT_FROM_WIN32(GetLastError() == ERROR_SUCCESS ? ERROR_BUFFER_OVERFLOW : GetLastError());
		wchar_t temporaryFile[MAX_PATH]{};
		if (!GetTempFileNameW(temporaryFolder, L"AML", 0, temporaryFile)) return HRESULT_FROM_WIN32(GetLastError());
		path = temporaryFile;
		const std::string utf8Lyrics = ToUtf8(lyrics);
		if (utf8Lyrics.empty())
		{
			DeleteFileW(path.c_str());
			path.clear();
			return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
		}
		HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
		if (file == INVALID_HANDLE_VALUE)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			DeleteFileW(path.c_str());
			path.clear();
			return error;
		}
		DWORD written = 0;
		const BOOL writeSucceeded = WriteFile(file, utf8Lyrics.data(), static_cast<DWORD>(utf8Lyrics.size()), &written, nullptr);
		const DWORD writeError = writeSucceeded ? (written == utf8Lyrics.size() ? ERROR_SUCCESS : ERROR_WRITE_FAULT) : GetLastError();
		const BOOL closeSucceeded = CloseHandle(file);
		if (writeError != ERROR_SUCCESS || !closeSucceeded)
		{
			const HRESULT error = HRESULT_FROM_WIN32(writeError != ERROR_SUCCESS ? writeError : GetLastError());
			DeleteFileW(path.c_str());
			path.clear();
			return error;
		}
		return S_OK;
	}

	DWORD WINAPI GenerateSungSongWorker(void* parameter)
	{
		const UseCancelScope useScope(&g_speechCancel);
		std::unique_ptr<SongGenerationTask> task(static_cast<SongGenerationTask*>(parameter));
		std::wstring lyricsPath;
		try
		{
			task->failedStep = L"Preparing a temporary UTF-8 lyrics file";
			task->result = WriteTemporaryLyrics(task->lyrics, lyricsPath);
			const std::wstring logPath = task->outputPath + L".acemusic.log";
			if (SUCCEEDED(task->result))
			{
				const std::wstring commandLine = QuoteWindowsArgument(task->executable) + L" run " +
					QuoteWindowsArgument(task->description) + L" --lyrics-file " + QuoteWindowsArgument(lyricsPath) +
					L" --duration " + std::to_wstring(task->durationSeconds) + L" -o " +
					QuoteWindowsArgument(task->outputPath) + L" --json --quiet";
				std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
				mutableCommand.push_back(L'\0');
				SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
				HANDLE nullDevice = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
					FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				HANDLE errorLog = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
					CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (nullDevice == INVALID_HANDLE_VALUE || errorLog == INVALID_HANDLE_VALUE)
				{
					const DWORD error = GetLastError();
					if (nullDevice != INVALID_HANDLE_VALUE) CloseHandle(nullDevice);
					if (errorLog != INVALID_HANDLE_VALUE) CloseHandle(errorLog);
					task->failedStep = L"Preparing ACE Music process output";
					task->result = HRESULT_FROM_WIN32(error);
				}
				else
				{
					STARTUPINFOW startup{};
					startup.cb = sizeof(startup);
					startup.dwFlags = STARTF_USESTDHANDLES;
					startup.hStdInput = nullDevice;
					startup.hStdOutput = nullDevice;
					startup.hStdError = errorLog;
					PROCESS_INFORMATION process{};
					task->failedStep = L"Running ACE Music sung-song generation";
					const BOOL created = StartProcess(task->executable.c_str(), mutableCommand.data(), TRUE, CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS,
			nullptr, &startup, &process);
					CloseHandle(nullDevice);
					CloseHandle(errorLog);
					if (!created) task->result = HRESULT_FROM_WIN32(GetLastError());
					else
					{
						const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
						if (waitResult != WAIT_OBJECT_0) task->result = HRESULT_FROM_WIN32(GetLastError());
						else
						{
							DWORD exitCode = 0;
							if (!GetExitCodeProcess(process.hProcess, &exitCode)) task->result = HRESULT_FROM_WIN32(GetLastError());
							else task->result = exitCode == 0 ? S_OK : HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED);
						}
						CloseHandle(process.hThread);
						CloseHandle(process.hProcess);
					}
					if (FAILED(task->result)) task->errorDetail = ReadUtf8File(logPath);
					DeleteFileW(logPath.c_str());
				}
			}
		}
		catch (const std::exception& error)
		{
			task->failedStep = L"Running ACE Music song generation";
			const char* detail = error.what();
			const int length = MultiByteToWideChar(CP_UTF8, 0, detail, -1, nullptr, 0);
			if (length > 1)
			{
				task->errorDetail.resize(static_cast<size_t>(length));
				MultiByteToWideChar(CP_UTF8, 0, detail, -1, task->errorDetail.data(), length);
				task->errorDetail.pop_back();
			}
			task->result = E_FAIL;
		}
		if (SUCCEEDED(task->result) && !FileMeetsMinimumSize(task->outputPath, 44))
		{
			task->failedStep = L"Validating the generated WAV file";
			task->result = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
		}
		if (FAILED(task->result) && TaskCancelled()) task->result = CancelledResult;
		if (!lyricsPath.empty()) DeleteFileW(lyricsPath.c_str());
		SongGenerationTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, SongCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
			delete completedTask;
		return 0;
	}

	void GenerateSungSong(HWND owner)
	{
		if (g_audioGenerationRunning || g_videoGenerationRunning)
		{
			MessageBoxW(owner, L"Wait for the current audio or video task to finish before starting a song.",
				L"Another task is running", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (g_singingEngineExecutable.empty() || GetFileAttributesW(g_singingEngineExecutable.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			MessageBoxW(owner, L"Set up ACE Music V1 Flash from Help, then select its acemusic.exe command in Help → Select ACE Music command.",
				L"Singing engine not configured", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const std::wstring lyrics = ReadCurrentScript();
		if (lyrics.find_first_not_of(L" \t\r\n") == std::wstring::npos)
		{
			MessageBoxW(owner, L"Write or insert song lyrics before generating a sung song.",
				L"Lyrics needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		SongGenerationOptions options;
		if (DialogBoxParamW(g_instance, MAKEINTRESOURCEW(IDD_SONG_OPTIONS), owner,
			SongOptionsDialogProc, reinterpret_cast<LPARAM>(&options)) != IDOK)
		{
			return;
		}
		if (lyrics.size() + options.description.size() > 4096)
		{
			MessageBoxW(owner, L"ACE Music supports up to 4,096 combined characters for the description and lyrics. Shorten either the lyrics or description and try again.",
				L"Prompt is too long", MB_OK | MB_ICONINFORMATION);
			return;
		}
		std::wstring outputPath;
		if (!ChooseOutputPath(owner, outputPath, L"sung-song.wav")) return;
		std::unique_ptr<SongGenerationTask> task(new (std::nothrow) SongGenerationTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start song generation.", L"Could not generate song", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		task->executable = g_singingEngineExecutable;
		task->description = std::move(options.description);
		task->lyrics = lyrics;
		task->outputPath = std::move(outputPath);
		task->durationSeconds = options.durationSeconds;
		g_speechCancel.Reset();
		g_speechStartedAt = CurrentFileTime();
		g_audioGenerationRunning = true;
		g_audioOutputPath = task->outputPath;
		g_songGenerationRunning = true;
		g_audioGenerationUsesKokoro = false;
		EnableWindow(g_generateButton, FALSE);
		EnableWindow(g_previewButton, FALSE);
		EnableWindow(g_speechEngineCombo, FALSE);
		UpdateCharacterCount();
		SetStatus(L"Starting ACE Music. First song may take longer while the models load...");
		StartAudioProgress(owner);
		UpdateWindow(g_statusLabel);
		HANDLE worker = CreateThread(nullptr, 0, GenerateSungSongWorker, task.get(), 0, nullptr);
		if (!worker)
		{
			const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
			g_audioGenerationRunning = false;
			g_songGenerationRunning = false;
			EnableWindow(g_speechEngineCombo, TRUE);
			StopAudioProgress(owner);
			UpdateCharacterCount();
			SetStatus(L"Could not start sung-song generation.");
			const std::wstring detail = L"Could not start song generation.\n\n" + HResultMessage(error);
			MessageBoxW(owner, detail.c_str(), L"Could not generate song", MB_OK | MB_ICONERROR);
			return;
		}
		task.release();
		CloseHandle(worker);
	}

	void CompleteSungSong(SongGenerationTask* task)
	{
		std::unique_ptr<SongGenerationTask> completedTask(task);
		g_audioGenerationRunning = false;
		g_songGenerationRunning = false;
		EnableWindow(g_speechEngineCombo, TRUE);
		StopAudioProgress(task->owner);
		UpdateCharacterCount();
		if (task->result == CancelledResult && g_speechCancel.Requested())
		{
			DeleteIfWrittenSince(task->outputPath, g_speechStartedAt);
			SetStatus(L"Song generation cancelled.");
			return;
		}
		if (FAILED(task->result))
		{
			SetStatus(L"Sung-song generation failed.");
			std::wstring detail = L"ACE Music failed while " + task->failedStep + L".\n\n" + HResultMessage(task->result);
			if (!task->errorDetail.empty()) detail += L"\n\nACE Music details:\n" + task->errorDetail;
			MessageBoxW(task->owner, detail.c_str(), L"Could not generate song", MB_OK | MB_ICONERROR);
			return;
		}
		g_lastAudioPath = task->outputPath;
		g_lastNarration = task->lyrics;
		g_lastAudioPodcastMode = false;
		EnableWindow(g_previewButton, TRUE);
		UpdateVideoButtons();
		SetStatus(L"Sung song generated successfully by ACE Music.");
		const std::wstring message = L"Your sung song has been saved as a WAV file:\n" + task->outputPath +
			L"\n\nYou can play it here or use it as narration audio for a video export.";
		MessageBoxW(task->owner, message.c_str(), L"Song ready", MB_OK | MB_ICONINFORMATION);
	}

	DWORD WINAPI GenerateAudioWorker(void* parameter)
	{
		const StayAwake stayAwake;
		const UseCancelScope useScope(&g_speechCancel);
		std::unique_ptr<AudioGenerationTask> task(static_cast<AudioGenerationTask*>(parameter));
		SetEncodingProcessPriority();  // Set high priority for encoding performance
		try
		{
			if (task->podcastMode)
			{
				task->result = RunPodcastSpeech(task->owner, task->text, task->outputPath,
					task->executable, task->modelPath, task->rate, task->hostEngine, task->guestEngine,
					task->hostVoiceSelection, task->guestVoiceSelection, task->failedStep, task->errorDetail);
			}
			else if (task->useKinyarwanda)
			{
				task->result = RunKinyarwanda(task->owner, task->text, task->outputPath,
					task->rate, task->failedStep, task->errorDetail);
			}
			else if (task->useKokoro)
			{
				task->result = RunKokoro(task->owner, task->text, task->outputPath, task->kokoroVoice,
					task->rate, task->failedStep, task->errorDetail, false, task->useOpenVino, task->openVinoModel,
					false, L"af_sarah", L"am_michael", task->kokoroLanguageCode);
			}
			else
			{
				task->result = RunPiper(task->owner, task->executable, task->modelPath, task->text,
					task->outputPath, task->rate, task->failedStep, task->errorDetail);
			}
		}
		catch (const std::exception& error)
		{
			task->failedStep = task->podcastMode ? L"Running mixed-engine podcast synthesis" :
				(task->useKinyarwanda ? L"Running the Kinyarwanda MMS engine" :
					(task->useKokoro ? L"Running the Kokoro engine" : L"Running the local Piper engine"));
			const char* detail = error.what();
			const int length = MultiByteToWideChar(CP_UTF8, 0, detail, -1, nullptr, 0);
			if (length > 1)
			{
				task->errorDetail.resize(static_cast<size_t>(length));
				MultiByteToWideChar(CP_UTF8, 0, detail, -1, task->errorDetail.data(), length);
				task->errorDetail.pop_back();
			}
			task->result = E_FAIL;
		}
		if (SUCCEEDED(task->result))
		{
			task->failedStep = L"Making the generated speech comfortably loud without clipping";
			task->result = NormalizeSpeechWav(task->outputPath);
		}
		if (FAILED(task->result) && TaskCancelled()) task->result = CancelledResult;
		AudioGenerationTask* completedTask = task.release();
		if (!PostMessageW(completedTask->owner, AudioCompleteMessage, 0, reinterpret_cast<LPARAM>(completedTask)))
		{
			delete completedTask;
		}
		return 0;
	}

	void GenerateAudio(HWND owner)
	{
		if (SpeechBusy()) return;
		const int length = GetWindowTextLengthW(g_editor);
		if (length <= 0)
		{
			MessageBoxW(owner, L"Enter some text before generating audio.", L"Nothing to read", MB_OK | MB_ICONINFORMATION);
			return;
		}

		std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
		GetWindowTextW(g_editor, buffer.data(), static_cast<int>(buffer.size()));
		const int selectedEngine = static_cast<int>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
		const bool useKinyarwanda = selectedEngine == static_cast<int>(KinyarwandaEngineSelection);
		const bool useKokoro = IsKokoroSelection(selectedEngine);
		if (g_podcastMode && (!PodcastEngineReady(g_hostEngineSelection) || !PodcastEngineReady(g_guestEngineSelection)))
		{
			MessageBoxW(owner, L"Set up the selected engine for both podcast speakers. Choose Piper or an installed Kokoro backend for each speaker.",
				L"Podcast voice setup needed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const bool useOpenVino = useKokoro && SelectedKokoroUsesOpenVino();
		const int openVinoModel = useOpenVino ? SelectedKokoroOpenVinoModel() : 1;
		if (!g_podcastMode && useKinyarwanda && !KinyarwandaRuntimeReady())
		{
			MessageBoxW(owner, L"Install the Kinyarwanda MMS model from the Help menu before generating speech.",
				L"Kinyarwanda model is not installed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (!g_podcastMode && useKokoro && !KokoroRuntimeReady(useOpenVino, openVinoModel))
		{
			MessageBoxW(owner, useOpenVino
				? L"Install the Kokoro OpenVINO GPU engine from the Help menu before generating with this voice."
				: L"Install the Kokoro DirectML GPU engine from the Help menu before generating with this voice.",
				L"Kokoro is not installed", MB_OK | MB_ICONINFORMATION);
			return;
		}
		if (!g_podcastMode && !useKokoro && !useKinyarwanda && (g_piperExecutable.empty() || g_voiceModelPath.empty()))
		{
			MessageBoxW(owner, L"Choose the Piper executable and a matching .onnx voice model before generating audio.",
				L"Local voice not configured", MB_OK | MB_ICONINFORMATION);
			return;
		}

		const std::wstring sourceScript = buffer.data();
		const bool songLyrics = !g_podcastMode && ContainsSongSection(sourceScript);
		const std::wstring spokenText = g_podcastMode ? sourceScript : MakeSpokenText(sourceScript);
		if (!g_podcastMode && spokenText.find_first_not_of(L" \t\r\n") == std::wstring::npos)
		{
			MessageBoxW(owner, L"Add lyric or script lines below the section labels before generating a spoken demo.",
				L"Nothing to read", MB_OK | MB_ICONINFORMATION);
			return;
		}
		std::wstring path;
		if (!ChooseOutputPath(owner, path))
		{
			return;
		}
		if (g_videoGenerationRunning && SameFile(path, g_videoWavPath))
		{
			MessageBoxW(owner, L"The video being rendered is reading that WAV file. Save the new audio under another name.",
				L"File in use", MB_OK | MB_ICONINFORMATION);
			return;
		}

		std::unique_ptr<AudioGenerationTask> task(new (std::nothrow) AudioGenerationTask);
		if (!task)
		{
			MessageBoxW(owner, L"Not enough memory to start audio generation.", L"Could not generate audio", MB_OK | MB_ICONERROR);
			return;
		}
		task->owner = owner;
		task->text = std::move(spokenText);
		task->chapterScript = sourceScript;
		task->outputPath = std::move(path);
		task->executable = g_piperExecutable;
		task->modelPath = g_voiceModelPath;
		task->rate = static_cast<int>(SendMessageW(g_rateSlider, TBM_GETPOS, 0, 0));
		task->useKokoro = useKokoro;
		task->useKinyarwanda = useKinyarwanda;
		task->useOpenVino = useOpenVino;
		task->openVinoModel = openVinoModel;
		task->kokoroVoice = SelectedKokoroVoice();
		task->kokoroLanguageCode = SelectedKokoroLanguageCode();
		task->podcastMode = g_podcastMode;
		task->songLyrics = songLyrics;
		task->hostVoice = PodcastVoiceId(g_hostVoiceSelection);
		task->guestVoice = PodcastVoiceId(g_guestVoiceSelection);
		task->hostVoiceSelection = g_hostVoiceSelection;
		task->guestVoiceSelection = g_guestVoiceSelection;
		task->hostEngine = g_hostEngineSelection;
		task->guestEngine = g_guestEngineSelection;
		g_audioGenerationUsesKokoro = !g_podcastMode && useKokoro;
		g_audioGenerationUsesOpenVino = !g_podcastMode && useOpenVino;
		g_kokoroProgressCurrent = 0;
		g_kokoroProgressTotal = 0;

		g_speechCancel.Reset();
		g_speechStartedAt = CurrentFileTime();
		g_audioGenerationRunning = true;
		g_audioOutputPath = task->outputPath;
		EnableWindow(g_previewButton, FALSE);
		EnableWindow(g_speechEngineCombo, FALSE);
		UpdateCharacterCount();
		SetStatus(g_podcastMode ? L"Generating podcast dialogue with the selected speaker engines... 00:00 elapsed" :
			(songLyrics ? L"Generating a spoken lyric demo (not singing)... 00:00 elapsed" :
				(useKinyarwanda ? L"Generating Kinyarwanda speech on CPU... 00:00 elapsed" :
					(useKokoro
						? (useOpenVino ? L"Generating speech with Kokoro OpenVINO GPU... 00:00 elapsed" : L"Generating speech with Kokoro DirectML... 00:00 elapsed")
						: L"Generating audio... 00:00 elapsed"))));
		StartAudioProgress(owner);
		UpdateWindow(g_statusLabel);

		// Generate unique task ID for tracking
		task->taskId = GenerateTaskId();

		// Use parallel queue if enabled, otherwise use direct thread
		if (g_parallelProcessingEnabled)
		{
			EncodingTask queueTask;
			queueTask.taskId = task->taskId;
			queueTask.type = TaskType::Audio;
			queueTask.taskPointer = task.get();
			queueTask.priority = 9; // Audio generation priority
			EnqueueEncodingTask(queueTask);
			task.release(); // Queue now owns the task
		}
		else
		{
			// Fallback to direct CreateThread for sequential execution
			HANDLE worker = CreateThread(nullptr, 0, GenerateAudioWorker, task.get(), 0, nullptr);
			if (!worker)
			{
				const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
				g_audioGenerationRunning = false;
				g_audioGenerationUsesKokoro = false;
				g_audioGenerationUsesOpenVino = false;
				EnableWindow(g_speechEngineCombo, TRUE);
				StopAudioProgress(owner);
				UpdateCharacterCount();
				SetStatus(L"Could not start audio generation.");
				wchar_t code[32]{};
				swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(error));
				const std::wstring detail = L"Could not start audio generation.\n\n" + HResultMessage(error) + L"\nError code: " + code;
				MessageBoxW(owner, detail.c_str(), L"Could not generate audio", MB_OK | MB_ICONERROR);
				return;
			}
			task.release();
			CloseHandle(worker);
		}
	}

	void CompleteAudioGeneration(AudioGenerationTask* task)
	{
		g_audioGenerationRunning = false;
		g_audioGenerationUsesKokoro = false;
		g_audioGenerationUsesOpenVino = false;
		EnableWindow(g_speechEngineCombo, TRUE);
		StopAudioProgress(task->owner);
		UpdateCharacterCount();
		EnableWindow(g_previewButton, SUCCEEDED(task->result));
		if (task->result == CancelledResult && g_speechCancel.Requested())
		{
			DeleteIfWrittenSince(task->outputPath, g_speechStartedAt);
			DeleteIfWrittenSince(CaptionTimingsPath(task->outputPath), g_speechStartedAt);
			SetStatus(L"Audio generation cancelled.");
			delete task;
			return;
		}

		if (FAILED(task->result))
		{
			SetStatus(L"Audio generation failed.");
			wchar_t errorCode[32]{};
			swprintf_s(errorCode, L"0x%08lX", static_cast<unsigned long>(task->result));
			std::wstring detail = L"Failed while " + task->failedStep + L".\n\n" +
				HResultMessage(task->result) + L"\nError code: " + errorCode;
			if (!task->errorDetail.empty())
			{
				detail += task->podcastMode ? L"\n\nPodcast synthesis details:\n" :
					(task->useKinyarwanda ? L"\n\nKinyarwanda MMS details:\n" :
						(task->useKokoro ? L"\n\nKokoro details:\n" : L"\n\nPiper details:\n"));
				detail += task->errorDetail;
			}
			MessageBoxW(task->owner, detail.c_str(), L"Could not generate audio", MB_OK | MB_ICONERROR);
			delete task;
			return;
		}

		g_lastAudioPath = task->outputPath;
		g_lastNarration = task->chapterScript.empty() ? task->text : task->chapterScript;
		g_lastAudioPodcastMode = task->podcastMode;
		g_lastAudioHostVoice = task->hostVoiceSelection;
		g_lastAudioGuestVoice = task->guestVoiceSelection;
		g_lastAudioHostEngine = task->hostEngine;
		g_lastAudioGuestEngine = task->guestEngine;
		UpdateVideoButtons();
		SetStatus(task->podcastMode ? L"Podcast WAV file generated successfully." :
			(task->songLyrics ? L"Spoken lyric demo WAV generated. This is not sung vocals." :
				(task->useKinyarwanda ? L"Kinyarwanda speech WAV file generated successfully." :
					(task->useKokoro ? L"Kokoro speech WAV file generated successfully." : L"Speech WAV file generated successfully."))));
		MessageBoxW(task->owner, task->podcastMode
			? L"Your podcast dialogue WAV file has been saved."
			: (task->songLyrics ? L"Your spoken lyric demo WAV file has been saved. Current voice engines do not sing lyrics."
				: (task->useKinyarwanda ? L"Your Kinyarwanda speech audio has been saved as a WAV file."
					: (task->useKokoro ? L"Your Kokoro speech audio has been saved as a WAV file."
						: L"Your speech audio has been saved as a WAV file."))), L"Audio ready", MB_OK | MB_ICONINFORMATION);
		delete task;
	}

	// Actual implementation of parallel encoding worker initialization (called from the placeholder)
	HANDLE g_encodingWorkers[2]{};

	void JoinParallelEncodingWorkers()
	{
		for (HANDLE& worker : g_encodingWorkers)
		{
			if (worker)
			{
				WaitForSingleObject(worker, INFINITE);
				CloseHandle(worker);
				worker = nullptr;
			}
		}
	}

	void InitializeParallelEncodingWorkersImpl()
	{
		if (!g_parallelProcessingEnabled) return;

		const TaskType types[2] = { TaskType::Video, TaskType::Audio };
		for (int i = 0; i < 2; ++i)
		{
			g_encodingWorkers[i] = CreateThread(nullptr, 0, EncodingQueueWorker,
				reinterpret_cast<void*>(static_cast<INT_PTR>(types[i])), 0, nullptr);
		}
		if (!g_encodingWorkers[0] || !g_encodingWorkers[1])
		{
			// Fall back to one direct thread per job
			ShutdownParallelEncodingWorkers();
		}
	}

	// True when the tool behind a Help menu download or install entry is already on this computer.
	bool HelpToolInstalled(UINT command)
	{
		const auto exists = [](const std::wstring& path)
		{
			return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
		};
		const auto voice = [&](const wchar_t* name)
		{
			const std::wstring folder = GetDownloadDirectory();
			const std::wstring model = folder + L"\\" + name + L".onnx";
			return !folder.empty() && exists(model) && exists(model + L".json");
		};
		switch (command)
		{
		case IDM_DOWNLOAD_PIPER: return exists(g_piperExecutable);
		case IDM_DOWNLOAD_AMY: return voice(L"en_US-amy-medium");
		case IDM_DOWNLOAD_LESSAC: return voice(L"en_US-lessac-medium");
		case IDM_DOWNLOAD_LESSAC_HIGH: return voice(L"en_US-lessac-high");
		case IDM_DOWNLOAD_LJSPEECH_HIGH: return voice(L"en_US-ljspeech-high");
		case IDM_DOWNLOAD_LIBRITTS_HIGH: return voice(L"en_US-libritts-high");
		case IDM_INSTALL_KOKORO: return KokoroRuntimeReady(false, 1);
		case IDM_INSTALL_KOKORO_OPENVINO: return KokoroRuntimeReady(true, 1);
		case IDM_INSTALL_KOKORO_OPENVINO_FP16: return KokoroRuntimeReady(true, 2);
		case IDM_INSTALL_KINYARWANDA: return KinyarwandaRuntimeReady();
		case IDM_INSTALL_WHISPER: return WhisperRuntimeReady();
		case IDM_DOWNLOAD_FFMPEG: return exists(g_ffmpegExecutable);
		case IDM_INSTALL_SINGING_ENGINE: return exists(g_singingEngineExecutable);
		default: return false;
		}
	}

	// Tools this app downloads. Only their files under the app's downloads folder are ever deleted.
	struct DownloadedTool
	{
		const wchar_t* name;
		const wchar_t* paths[2]; // relative to the downloads folder; a folder or a file
	};

	constexpr DownloadedTool DownloadedTools[] = {
		{ L"Piper engine", { L"piper", L"piper_windows_amd64.zip" } },
		{ L"Amy voice", { L"en_US-amy-medium.onnx", L"en_US-amy-medium.onnx.json" } },
		{ L"Lessac voice (medium)", { L"en_US-lessac-medium.onnx", L"en_US-lessac-medium.onnx.json" } },
		{ L"Lessac High voice", { L"en_US-lessac-high.onnx", L"en_US-lessac-high.onnx.json" } },
		{ L"LJ Speech High voice", { L"en_US-ljspeech-high.onnx", L"en_US-ljspeech-high.onnx.json" } },
		{ L"LibriTTS High voice", { L"en_US-libritts-high.onnx", L"en_US-libritts-high.onnx.json" } },
		{ L"Kokoro (all engines and models)", { L"kokoro", nullptr } },
		{ L"Kinyarwanda MMS voice", { L"kinyarwanda", nullptr } },
		{ L"Whisper captions", { L"whisper", nullptr } },
		{ L"FFmpeg", { L"ffmpeg", L"ffmpeg-release-essentials.zip" } },
	};
	constexpr UINT UninstallFirstCommand = 6000;

	// True when any file of the tool is present, so a broken or partial install can be removed too.
	bool ToolHasFiles(const DownloadedTool& tool)
	{
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty()) return false;
		for (const wchar_t* relative : tool.paths)
		{
			if (!relative) continue;
			const std::filesystem::path path(downloads + L"\\" + relative);
			std::error_code error;
			if (std::filesystem::is_regular_file(path, error)) return true;
			// The app creates some tool folders empty just by checking them.
			if (std::filesystem::is_directory(path, error) && !std::filesystem::is_empty(path, error)) return true;
		}
		return false;
	}

	void AddUninstallMenu(HMENU helpMenu)
	{
		const HMENU tools = CreatePopupMenu();
		if (!tools) return;
		for (UINT index = 0; index < ARRAYSIZE(DownloadedTools); ++index)
		{
			if (ToolHasFiles(DownloadedTools[index]))
				AppendMenuW(tools, MF_STRING, UninstallFirstCommand + index,
					(std::wstring(DownloadedTools[index].name) + L"...").c_str());
		}
		if (GetMenuItemCount(tools) == 0)
		{
			DestroyMenu(tools);
			return;
		}
		// Just above About
		InsertMenuW(helpMenu, IDM_ABOUT, MF_BYCOMMAND | MF_POPUP, reinterpret_cast<UINT_PTR>(tools),
			L"Uninstall downloaded tools");
	}

	void UninstallTool(HWND owner, const DownloadedTool& tool)
	{
		if (g_audioGenerationRunning || g_videoGenerationRunning || g_exportQueueRunning || g_voiceDownloadRunning ||
			g_ffmpegSetupRunning || g_kokoroSetupRunning || g_kinyarwandaSetupRunning || g_whisperSetupRunning)
		{
			MessageBoxW(owner, L"Wait until the current generation, export or download finishes before uninstalling a tool.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return;
		}
		const std::wstring downloads = GetDownloadDirectory();
		if (downloads.empty()) return;
		unsigned long long bytes = 0;
		for (const wchar_t* relative : tool.paths)
		{
			if (!relative) continue;
			const std::filesystem::path path(downloads + L"\\" + relative);
			std::error_code error;
			if (std::filesystem::is_regular_file(path, error))
			{
				const auto size = std::filesystem::file_size(path, error);
				if (!error) bytes += size;
				continue;
			}
			for (std::filesystem::recursive_directory_iterator entry(path, error), end; !error && entry != end; entry.increment(error))
			{
				std::error_code sizeError;
				if (!entry->is_regular_file(sizeError)) continue;
				const auto size = entry->file_size(sizeError);
				if (!sizeError) bytes += size;
			}
		}
		const std::wstring prompt = L"Uninstall " + std::wstring(tool.name) + L"?\n\nThis deletes about " +
			std::to_wstring((bytes + 1024 * 1024 - 1) / (1024 * 1024)) + L" MB from:\n" + downloads +
			L"\n\nYou can download it again from the Help menu.";
		if (MessageBoxW(owner, prompt.c_str(), L"Uninstall tool", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
			return;

		SetStatus((L"Uninstalling " + std::wstring(tool.name) + L"...").c_str());
		const HCURSOR previous = SetCursor(LoadCursor(nullptr, IDC_WAIT));
		bool failed = false;
		for (const wchar_t* relative : tool.paths)
		{
			if (!relative) continue;
			std::error_code error;
			std::filesystem::remove_all(std::filesystem::path(downloads + L"\\" + relative), error);
			failed = failed || static_cast<bool>(error);
		}
		SetCursor(previous);

		// Forget settings that pointed at a deleted file. A tool chosen from elsewhere is left alone.
		const auto forgetIfDeleted = [&](std::wstring& path)
		{
			if (!path.empty() && _wcsnicmp(path.c_str(), downloads.c_str(), downloads.size()) == 0 &&
				GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
				path.clear();
		};
		forgetIfDeleted(g_piperExecutable);
		forgetIfDeleted(g_voiceModelPath);
		forgetIfDeleted(g_ffmpegExecutable);
		SaveSettings(owner);
		if (g_piperExecutable.empty()) SetWindowTextW(g_piperButton, L"Set up Piper...");
		if (g_ffmpegExecutable.empty()) SetWindowTextW(g_ffmpegButton, L"Set FFmpeg...");
		RefreshVoiceModelDropdown();
		UpdateSpeechEngineLabel();
		UpdateCharacterCount();
		if (failed)
		{
			SetStatus(L"Some files could not be deleted.");
			MessageBoxW(owner, L"Some files could not be deleted. Close any program that is using them and try again.",
				L"Uninstall incomplete", MB_OK | MB_ICONWARNING);
			return;
		}
		SetStatus((std::wstring(tool.name) + L" uninstalled.").c_str());
	}

	// Refills the Help menu each time it opens, leaving out what is already installed.
	// A tool that is deleted later shows up again.
	void RefreshHelpMenu(HMENU helpMenu)
	{
		const HMENU full = LoadMenuW(g_instance, MAKEINTRESOURCEW(IDC_AUDIOMAKE));
		if (!full) return;
		const HMENU source = GetSubMenu(full, 2);
		while (source && GetMenuItemCount(helpMenu) > 0) DeleteMenu(helpMenu, 0, MF_BYPOSITION);
		for (int index = 0; source && index < GetMenuItemCount(source); ++index)
		{
			wchar_t text[160]{};
			MENUITEMINFOW item{ sizeof(item) };
			item.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING;
			item.dwTypeData = text;
			item.cch = ARRAYSIZE(text);
			if (GetMenuItemInfoW(source, index, TRUE, &item) && !HelpToolInstalled(item.wID))
				InsertMenuItemW(helpMenu, GetMenuItemCount(helpMenu), TRUE, &item);
		}
		DestroyMenu(full);
		AddUninstallMenu(helpMenu);
	}

	void CancelRunningTasks(HWND owner)
	{
		bool cancelSpeech = g_audioGenerationRunning;
		bool cancelVideo = g_videoGenerationRunning;
		if (cancelSpeech && cancelVideo)
		{
			const int choice = MessageBoxW(owner,
				L"Audio and video are both running.\n\nYes: cancel the video export.\nNo: cancel the audio generation.\nCancel: keep both running.",
				L"Cancel which task?", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
			if (choice != IDYES && choice != IDNO) return;
			cancelVideo = choice == IDYES;
			cancelSpeech = choice == IDNO;
		}
		else if (!(cancelSpeech || cancelVideo) || MessageBoxW(owner,
			cancelVideo ? L"Cancel this video export? The unfinished video is deleted."
				: L"Cancel this audio generation? The unfinished file is deleted.",
			L"Cancel task", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
		{
			return;
		}
		// The task may have finished while the question was open
		if (cancelVideo && g_videoGenerationRunning) g_videoCancel.Cancel();
		if (cancelSpeech && g_audioGenerationRunning) g_speechCancel.Cancel();
		if ((cancelVideo && g_videoGenerationRunning) || (cancelSpeech && g_audioGenerationRunning))
			SetStatus(L"Cancelling...");
	}

	void LayoutControls(HWND window)
	{
		RECT client{};
		GetClientRect(window, &client);
		const int width = client.right - client.left;
		const int height = client.bottom - client.top;
		const int margin = 20;
		const int pad = 16;
		const int gap = 10;
		const int contentWidth = width - margin * 2;
		const int inner = margin + pad;
		const int innerWidth = contentWidth - pad * 2;
		auto place = [&](int id, int x, int y, int w, int h) { MoveWindow(GetDlgItem(window, id), x, y, w, h, TRUE); };
		auto& cards = theme::Cards();
		cards.clear();
		auto card = [&](int x, int y, int w, int h) { cards.push_back({ x, y, x + w, y + h }); };

		place(1100, margin, 8, contentWidth, 34);
		place(1101, margin, 42, contentWidth, 22);

		// Step 1: voice, step 2: video
		const int top = 70;
		const int topHeight = 138;
		const int videoWidth = 340;
		const int voiceWidth = contentWidth - videoWidth - gap;
		const int videoX = margin + voiceWidth + gap;
		card(margin, top, voiceWidth, topHeight);
		card(videoX, top, videoWidth, topHeight);
		place(1108, inner, top + 8, voiceWidth - pad * 2, 22);
		MoveWindow(g_speechEngineCombo, inner, top + 34, voiceWidth - pad * 2, 200, TRUE);
		MoveWindow(g_piperButton, inner, top + 68, 140, 30, TRUE);
		MoveWindow(g_modelCombo, inner + 148, top + 70, voiceWidth - pad * 2 - 148, 200, TRUE);
		MoveWindow(g_voiceLabel, inner, top + 101, voiceWidth - pad * 2 - 150, 34, TRUE);
		MoveWindow(g_kokoroSetupButton, margin + voiceWidth - pad - 142, top + 102, 142, 30, TRUE);
		const int half = (videoWidth - pad * 2 - 8) / 2;
		place(1107, videoX + pad, top + 8, videoWidth - pad * 2, 22);
		MoveWindow(g_ffmpegButton, videoX + pad, top + 36, half, 32, TRUE);
		MoveWindow(g_imagesButton, videoX + pad + half + 8, top + 36, half, 32, TRUE);
		MoveWindow(g_backgroundAudioButton, videoX + pad, top + 76, half, 32, TRUE);
		MoveWindow(g_whisperSetupButton, videoX + pad + half + 8, top + 76, half, 32, TRUE);

		// What is installed
		const int toolsTop = top + topHeight + gap;
		card(margin, toolsTop, contentWidth, 46);
		MoveWindow(g_toolsStatusLabel, inner, toolsTop + 4, innerWidth, 38, TRUE);

		// Step 3: script
		const int scriptTop = toolsTop + 46 + gap;
		const int footerHeight = 110;
		const int footerTop = height - margin / 2 - footerHeight;
		const int scriptHeight = footerTop - gap - scriptTop;
		card(margin, scriptTop, contentWidth, scriptHeight);
		place(1102, inner, scriptTop + 10, innerWidth - 220, 22);
		MoveWindow(g_podcastModeCheck, margin + contentWidth - pad - 205, scriptTop + 8, 205, 26, TRUE);
		int editorTop = scriptTop + 38;
		if (g_podcastMode)
		{
			// The section heading is implied by the Host and Guest labels.
			MoveWindow(g_podcastSection, 0, 0, 0, 0, TRUE);
			MoveWindow(g_hostEngineLabel, inner, editorTop + 4, 108, 22, TRUE);
			MoveWindow(g_hostEngineCombo, inner + 112, editorTop, 190, 200, TRUE);
			MoveWindow(g_hostVoiceLabel, inner + 314, editorTop + 4, 44, 22, TRUE);
			MoveWindow(g_hostVoiceCombo, inner + 362, editorTop, 160, 200, TRUE);
			MoveWindow(g_guestEngineLabel, inner, editorTop + 36, 108, 22, TRUE);
			MoveWindow(g_guestEngineCombo, inner + 112, editorTop + 32, 190, 200, TRUE);
			MoveWindow(g_guestVoiceLabel, inner + 314, editorTop + 36, 44, 22, TRUE);
			MoveWindow(g_guestVoiceCombo, inner + 362, editorTop + 32, 160, 200, TRUE);
			editorTop += 68;
		}
		const int editorHeight = (std::max)(60, scriptTop + scriptHeight - 30 - editorTop);
		card(inner - 4, editorTop - 2, innerWidth + 8, editorHeight + 4);
		MoveWindow(g_editor, inner, editorTop, innerWidth, editorHeight, TRUE);
		MoveWindow(g_characterCount, inner, scriptTop + scriptHeight - 24, innerWidth, 20, TRUE);

		// Footer: status and progress, then speed and actions
		card(margin, footerTop, contentWidth, footerHeight);
		MoveWindow(g_statusLabel, inner, footerTop + 10, innerWidth, 22, TRUE);
		MoveWindow(g_audioProgress, inner, footerTop + 36, innerWidth, 8, TRUE);
		const int row = footerTop + 58;
		place(1103, inner, row + 8, 52, 22);
		place(1104, 0, 0, 0, 0);
		place(1105, 0, 0, 0, 0);
		MoveWindow(g_rateSlider, inner + 56, row + 3, 110, 32, TRUE);
		MoveWindow(g_rateValue, inner + 172, row + 8, 96, 22, TRUE);
		int right = margin + contentWidth - pad;
		auto action = [&](HWND button, int w)
		{
			right -= w;
			MoveWindow(button, right, row, w, 40, TRUE);
			right -= 8;
		};
		action(g_generateButton, 134);
		action(g_videoButton, 112);
		action(g_previewVideoButton, 124);
		action(g_previewButton, 88);
		action(g_clearButton, 66);
		action(g_cancelButton, 76);
		InvalidateRect(window, nullptr, TRUE);
	}

	ATOM RegisterMainClass(HINSTANCE instance, const wchar_t* className)
	{
		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.style = CS_HREDRAW | CS_VREDRAW;
		windowClass.lpfnWndProc = WndProc;
		windowClass.hInstance = instance;
		windowClass.hIcon = LoadIcon(instance, MAKEINTRESOURCE(IDI_AUDIOMAKE));
		windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
		windowClass.hbrBackground = theme::BackgroundBrush();
		windowClass.lpszMenuName = MAKEINTRESOURCEW(IDC_AUDIOMAKE);
		windowClass.lpszClassName = className;
		windowClass.hIconSm = LoadIcon(instance, MAKEINTRESOURCE(IDI_SMALL));
		return RegisterClassExW(&windowClass);
	}

	BOOL InitializeWindow(HINSTANCE instance, int showCommand, const wchar_t* title, const wchar_t* className)
	{
		g_instance = instance;
		LoadSettings();
		InitializePerformanceSettings();  // Initialize performance settings with hardware detection
		INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
		InitCommonControlsEx(&controls);

		HWND window = CreateWindowW(className, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
			CW_USEDEFAULT, CW_USEDEFAULT, 1100, 850, nullptr, nullptr, instance, nullptr);
		if (!window)
		{
			return FALSE;
		}
		InitializeParallelEncodingWorkers();

		g_uiFont = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
		HWND heading = CreateWindowW(L"STATIC", L"Audio Make", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(1100), instance, nullptr);
		HWND subtitle = CreateTextControl(window, L"Turn your script into speech, podcasts and ready-to-publish videos, all on your own computer.", 0, 1101);
		HWND editorLabel = CreateTextControl(window, L"3.  Write your script", 0, 1102);
		g_toolsSection = CreateWindowW(L"STATIC", L"", WS_CHILD,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(1125), instance, nullptr);
		g_toolsStatusLabel = CreateTextControl(window, L"AUDIO SETUP  Checking...\nVIDEO SETUP  Checking...", 0, 1122);
		CreateWindowW(L"STATIC", L"2.  Video (optional)", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(1107), instance, nullptr);
		CreateWindowW(L"STATIC", L"1.  Voice", WS_CHILD | WS_VISIBLE,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(1108), instance, nullptr);
		g_podcastSection = CreateWindowW(L"STATIC", L"", WS_CHILD,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(1126), instance, nullptr);
		g_podcastModeCheck = CreateWindowW(L"BUTTON", L"Podcast dialogue mode", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(PodcastModeId), instance, nullptr);
		g_hostVoiceLabel = CreateTextControl(window, L"Voice", 0, 1120);
		g_hostVoiceCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(HostVoiceComboId), instance, nullptr);
		g_guestVoiceLabel = CreateTextControl(window, L"Voice", 0, 1121);
		g_guestVoiceCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(GuestVoiceComboId), instance, nullptr);
		g_hostEngineLabel = CreateTextControl(window, L"Host engine", 0, 1123);
		g_hostEngineCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(HostEngineComboId), instance, nullptr);
		g_guestEngineLabel = CreateTextControl(window, L"Guest engine", 0, 1124);
		g_guestEngineCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(GuestEngineComboId), instance, nullptr);
		g_piperButton = CreateWindowW(L"BUTTON", L"Set up Piper...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(PiperButtonId), instance, nullptr);
		g_modelCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
			CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(ModelButtonId), instance, nullptr);
		g_voiceLabel = CreateTextControl(window, L"Choose Piper and a local voice model (.onnx) to enable neural speech.", 0, 1106);
		g_ffmpegButton = CreateWindowW(L"BUTTON", L"Set FFmpeg...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(FfmpegButtonId), instance, nullptr);
		g_imagesButton = CreateWindowW(L"BUTTON", L"Choose scenes...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(ImagesButtonId), instance, nullptr);
		g_backgroundAudioButton = CreateWindowW(L"BUTTON", L"Choose music...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(BackgroundAudioButtonId), instance, nullptr);
		g_whisperSetupButton = CreateWindowW(L"BUTTON", L"Set up captions...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(WhisperSetupButtonId), instance, nullptr);
		g_kokoroSetupButton = CreateWindowW(L"BUTTON", L"Set up Kokoro...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(KokoroSetupButtonId), instance, nullptr);
		g_speechEngineCombo = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(SpeechEngineComboId), instance, nullptr);
		g_editor = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
			ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(MainEditId), instance, nullptr);
		SendMessageW(g_editor, EM_SETLIMITTEXT, MaxScriptCharacters, 0);
		g_characterCount = CreateTextControl(window, L"0 characters", 0, CharacterCountId);
		HWND speedLabel = CreateTextControl(window, L"Speed", 0, 1103);
		HWND speedSlow = CreateTextControl(window, L"Slower", 0, 1104);
		g_rateSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
			TBS_NOTICKS | TBS_BOTH,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(RateSliderId), instance, nullptr);
		HWND speedFast = CreateTextControl(window, L"Faster", SS_RIGHT, 1105);
		g_rateValue = CreateTextControl(window, L"Normal", 0, RateValueId);
		g_statusLabel = CreateTextControl(window, L"Ready. Type or paste text to begin.", 0, StatusLabelId);
		g_audioProgress = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | PBS_MARQUEE,
			0, 0, 0, 0, window, nullptr, instance, nullptr);
		g_clearButton = CreateWindowW(L"BUTTON", L"Clear", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(ClearButtonId), instance, nullptr);
		g_cancelButton = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(CancelButtonId)), instance, nullptr);
		g_previewButton = CreateWindowW(L"BUTTON", L"Play last", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(PreviewButtonId), instance, nullptr);
		g_generateButton = CreateWindowW(L"BUTTON", L"Generate WAV", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(GenerateButtonId), instance, nullptr);
		g_previewVideoButton = CreateWindowW(L"BUTTON", L"Preview video", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(PreviewVideoButtonId), instance, nullptr);
		g_videoButton = CreateWindowW(L"BUTTON", L"Create MP4", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
			0, 0, 0, 0, window, reinterpret_cast<HMENU>(VideoButtonId), instance, nullptr);

		SetControlFont(heading);
		SetControlFont(g_editor);
		SetControlFont(g_clearButton);
		SetControlFont(g_cancelButton);
		SetControlFont(g_previewButton);
		SetControlFont(g_generateButton);
		SetControlFont(g_previewVideoButton);
		SetControlFont(g_piperButton);
		SetControlFont(g_modelCombo);
		SetControlFont(g_ffmpegButton);
		SetControlFont(g_imagesButton);
		SetControlFont(g_backgroundAudioButton);
		SetControlFont(g_whisperSetupButton);
		SetControlFont(g_kokoroSetupButton);
		SetControlFont(g_speechEngineCombo);
		SetControlFont(g_videoButton);
		SetControlFont(g_podcastModeCheck);
		SetControlFont(g_hostVoiceCombo);
		SetControlFont(g_guestVoiceCombo);
		SetControlFont(g_hostEngineCombo);
		SetControlFont(g_guestEngineCombo);
		SetControlFont(g_toolsSection);
		SetControlFont(g_podcastSection);
		SetControlFont(GetDlgItem(window, 1107));
		SetControlFont(GetDlgItem(window, 1108));
		// Every remaining label uses the same font.
		for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
			SetControlFont(child);
		g_headingFont = CreateFontW(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
		for (int id : { 1102, 1107, 1108 })
			SendMessageW(GetDlgItem(window, id), WM_SETFONT, reinterpret_cast<WPARAM>(g_headingFont), TRUE);
		SendMessageW(g_editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
		theme::AddTooltip(window, g_generateButton, L"Create a WAV audio file from your script");
		theme::AddTooltip(window, g_videoButton, L"Create an MP4 video with narration and captions");
		theme::AddTooltip(window, g_cancelButton, L"Stop the running audio or video task");
		theme::AddTooltip(window, g_previewVideoButton, L"Render a short sample of the video first");
		theme::AddTooltip(window, g_previewButton, L"Play the last audio you generated");
		theme::AddTooltip(window, g_imagesButton, L"Pick the pictures or clips shown in your video");
		theme::AddTooltip(window, g_backgroundAudioButton, L"Add background music to your video");
		theme::AddTooltip(window, g_ffmpegButton, L"FFmpeg is the free tool that builds videos");
		theme::AddTooltip(window, g_whisperSetupButton, L"Needed only for captions with Piper voices");
		g_titleFont = CreateFontW(-28, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
		SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(g_titleFont), TRUE);
		SendMessageW(g_rateSlider, TBM_SETRANGE, TRUE, MAKELPARAM(-5, 5));
		SendMessageW(g_rateSlider, TBM_SETTICFREQ, 1, 0);
		SendMessageW(g_rateSlider, TBM_SETPOS, TRUE, 0);
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Piper"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU US) - Sarah"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU US) - Bella"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU US) - Nicole"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU US) - Michael"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU UK) - James"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU UK) - Madison"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU UK) - Alice"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU UK) - Charlie"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU US) - Sarah"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU US) - Bella"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU US) - Nicole"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU US) - Michael"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU UK) - James"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU UK) - Madison"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU UK) - Alice"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO INT8 GPU UK) - Charlie"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU US) - Sarah"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU US) - Bella"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU US) - Nicole"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU US) - Michael"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU UK) - James"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU UK) - Madison"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU UK) - Alice"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kokoro (OpenVINO FP16 GPU UK) - Charlie"));
		SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Kinyarwanda MMS (CPU; non-commercial)"));
		static const wchar_t* podcastEngines[] = { L"Piper (current voice)", L"Kokoro DirectML", L"Kokoro OpenVINO INT8", L"Kokoro OpenVINO FP16" };
		for (const wchar_t* engine : podcastEngines)
		{
			SendMessageW(g_hostEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(engine));
			SendMessageW(g_guestEngineCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(engine));
		}
		static const wchar_t* podcastVoices[] = { 
			L"Sarah (US)", L"Bella (US)", L"Nicole (US)", L"Michael (US)",
			L"James (UK)", L"Madison (UK)", L"Alice (UK)", L"Charlie (UK)"
		};
		for (const wchar_t* voice : podcastVoices)
		{
			SendMessageW(g_hostVoiceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(voice));
			SendMessageW(g_guestVoiceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(voice));
		}
		SendMessageW(g_hostVoiceCombo, CB_SETCURSEL, g_hostVoiceSelection, 0);
		SendMessageW(g_guestVoiceCombo, CB_SETCURSEL, g_guestVoiceSelection, 0);
		SendMessageW(g_hostEngineCombo, CB_SETCURSEL, g_hostEngineSelection, 0);
		SendMessageW(g_guestEngineCombo, CB_SETCURSEL, g_guestEngineSelection, 0);
		SendMessageW(g_podcastModeCheck, BM_SETCHECK, g_podcastMode ? BST_CHECKED : BST_UNCHECKED, 0);
		SendMessageW(g_speechEngineCombo, CB_SETDROPPEDWIDTH, 250, 0);
		SendMessageW(g_speechEngineCombo, CB_SETCURSEL, g_speechEngineSelection, 0);
		SendMessageW(g_speechEngineCombo, CB_SETDROPPEDWIDTH, 360, 0);
		SendMessageW(g_modelCombo, CB_SETDROPPEDWIDTH, 360, 0);
		SendMessageW(g_hostVoiceCombo, CB_SETDROPPEDWIDTH, 200, 0);
		SendMessageW(g_guestVoiceCombo, CB_SETDROPPEDWIDTH, 200, 0);
		SendMessageW(g_hostEngineCombo, CB_SETDROPPEDWIDTH, 240, 0);
		SendMessageW(g_guestEngineCombo, CB_SETDROPPEDWIDTH, 240, 0);
		UpdatePodcastControls();
		RefreshVoiceModelDropdown();
		EnableWindow(g_previewButton, FALSE);
		EnableWindow(g_videoButton, FALSE);
		EnableWindow(g_previewVideoButton, FALSE);
		if (!g_ffmpegExecutable.empty())
		{
			SetWindowTextW(g_ffmpegButton, L"FFmpeg ready");
		}
		if (!g_backgroundAudioPath.empty())
		{
			SetWindowTextW(g_backgroundAudioButton, L"Music selected");
		}
		UpdateSpeechEngineLabel();
		LayoutControls(window);
		UpdateCharacterCount();
		ShowWindow(window, showCommand);
		UpdateWindow(window);
		RestoreAutosave(window);
		SetTimer(window, AutosaveTimerId, 3000, nullptr);
		return TRUE;
	}

	INT_PTR CALLBACK About(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
	{
		UNREFERENCED_PARAMETER(lParam);
		if (message == WM_INITDIALOG)
		{
			return static_cast<INT_PTR>(TRUE);
		}
		if (message == WM_COMMAND && (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL))
		{
			EndDialog(dialog, LOWORD(wParam));
			return static_cast<INT_PTR>(TRUE);
		}
		return static_cast<INT_PTR>(FALSE);
	}
}

namespace
{
LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message)
	{
	case WM_SIZE:
		LayoutControls(window);
		return 0;
	case WM_PAINT:
		theme::PaintWindow(window);
		return 0;
	case WM_CTLCOLORSTATIC:
	{
		const HWND control = reinterpret_cast<HWND>(lParam);
		const int id = GetDlgCtrlID(control);
		const bool muted = id == 1101 || id == 1106 || id == 1122 || id == CharacterCountId;
		return reinterpret_cast<LRESULT>(theme::ControlColor(window, reinterpret_cast<HDC>(wParam), control, muted));
	}
	case WM_NOTIFY:
	{
		const auto* header = reinterpret_cast<const NMHDR*>(lParam);
		wchar_t className[16]{};
		GetClassNameW(header->hwndFrom, className, ARRAYSIZE(className));
		if (header->code == NM_CUSTOMDRAW && _wcsicmp(className, L"Button") == 0 && header->hwndFrom != g_podcastModeCheck)
		{
			return theme::DrawButton(*reinterpret_cast<const NMCUSTOMDRAW*>(lParam),
				header->hwndFrom == g_generateButton, g_uiFont);
		}
		break;
	}
	case WM_INITMENUPOPUP:
		if (reinterpret_cast<HMENU>(wParam) == GetSubMenu(GetMenu(window), 2))
		{
			RefreshHelpMenu(reinterpret_cast<HMENU>(wParam));
			return 0;
		}
		break;
	case WM_TIMER:
		if (wParam == AudioProgressTimerId && g_audioGenerationRunning)
		{
			UpdateAudioProgressStatus();
			return 0;
		}
		if (wParam == AutosaveTimerId)
		{
			SaveAutosave();
			return 0;
		}
		break;
	case WM_GETMINMAXINFO:
	{
		auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
		limits->ptMinTrackSize.x = 1020;
		limits->ptMinTrackSize.y = 720;
		return 0;
	}
	case AudioStatusMessage:
		SetStatus(reinterpret_cast<const wchar_t*>(lParam));
		return 0;
	case AudioCompleteMessage:
		CompleteAudioGeneration(reinterpret_cast<AudioGenerationTask*>(lParam));
		return 0;
	case SongCompleteMessage:
		CompleteSungSong(reinterpret_cast<SongGenerationTask*>(lParam));
		return 0;
	case DownloadStatusMessage:
	{
		std::unique_ptr<std::wstring> status(reinterpret_cast<std::wstring*>(lParam));
		SetStatus(status->c_str());
		return 0;
	}
	case VoiceDownloadCompleteMessage:
		CompleteVoiceDownload(reinterpret_cast<VoiceDownloadTask*>(lParam));
		return 0;
	case KokoroSetupCompleteMessage:
		CompleteKokoroSetup(reinterpret_cast<KokoroSetupTask*>(lParam));
		return 0;
	case KinyarwandaSetupCompleteMessage:
		CompleteKinyarwandaSetup(reinterpret_cast<KinyarwandaSetupTask*>(lParam));
		return 0;
	case WhisperSetupCompleteMessage:
		CompleteWhisperSetup(reinterpret_cast<WhisperSetupTask*>(lParam));
		return 0;
	case FfmpegSetupCompleteMessage:
		CompleteFfmpegSetup(reinterpret_cast<FfmpegSetupTask*>(lParam));
		return 0;
	case KokoroCpuFallbackPromptMessage:
	{
		auto* prompt = reinterpret_cast<KokoroCpuFallbackPrompt*>(lParam);
		const bool useOpenVino = wParam != 0;
		prompt->accepted = MessageBoxW(window,
			useOpenVino
				? L"Kokoro could not generate speech using the Intel OpenVINO GPU. Would you like to retry using the CPU instead?\n\nCPU generation may take longer."
				: L"Kokoro could not generate speech using DirectML on the GPU. Would you like to retry using the CPU instead?\n\nCPU generation may take longer.",
			useOpenVino ? L"OpenVINO GPU generation failed" : L"DirectML GPU generation failed",
			MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
		return 0;
	}
	case KokoroProgressMessage:
		g_kokoroProgressCurrent = static_cast<int>(wParam);
		g_kokoroProgressTotal = static_cast<int>(lParam);
		SendMessageW(g_audioProgress, PBM_SETMARQUEE, FALSE, 0);
		SendMessageW(g_audioProgress, PBM_SETRANGE32, 0, g_kokoroProgressTotal);
		SendMessageW(g_audioProgress, PBM_SETPOS, g_kokoroProgressCurrent, 0);
		if (g_videoNarrationGeneration && g_kokoroProgressTotal > 0)
		{
			const int percent = (g_kokoroProgressCurrent * 100) / g_kokoroProgressTotal;
			wchar_t status[128]{};
			swprintf_s(status, L"Preparing narration: %d%% (%d/%d)", percent,
				g_kokoroProgressCurrent, g_kokoroProgressTotal);
			SetStatus(status);
		}
		else
		{
			UpdateAudioProgressStatus();
		}
		return 0;
	case VideoCompleteMessage:
		CompleteVideoGeneration(reinterpret_cast<VideoGenerationTask*>(lParam));
		return 0;
	case VideoProgressMessage:
	{
		std::unique_ptr<std::wstring> status(reinterpret_cast<std::wstring*>(lParam));
		g_videoStatus = *status;
		if (g_audioGenerationRunning) UpdateAudioProgressStatus();
		else SetStatus(status->c_str());
		return 0;
	}
	case VideoNarrationDoneMessage:
		// The speech engine is free again while FFmpeg renders
		if (g_videoNarrationGeneration)
		{
			g_videoNarrationGeneration = false;
			g_audioGenerationUsesKokoro = false;
			g_audioGenerationUsesOpenVino = false;
			StopAudioProgress(window);
			EnableWindow(g_speechEngineCombo, TRUE);
			EnableWindow(g_editor, TRUE);
			EnableWindow(g_rateSlider, TRUE);
			UpdateCharacterCount();
		}
		return 0;
	case WM_COMMAND:
		if (LOWORD(wParam) >= UninstallFirstCommand && LOWORD(wParam) < UninstallFirstCommand + ARRAYSIZE(DownloadedTools))
		{
			UninstallTool(window, DownloadedTools[LOWORD(wParam) - UninstallFirstCommand]);
			return 0;
		}
		switch (LOWORD(wParam))
		{
		case MainEditId:
			if (HIWORD(wParam) == EN_CHANGE)
			{
				g_editorDirty = true;
				UpdateCharacterCount();
			}
			return 0;
		case GenerateButtonId:
			GenerateAudio(window);
			return 0;
		case PiperButtonId:
			ChoosePiperExecutable(window);
			return 0;
		case ModelButtonId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				const int selection = static_cast<int>(SendMessageW(g_modelCombo, CB_GETCURSEL, 0, 0));
				const int browseIndex = static_cast<int>(g_availableVoiceModels.size()) + 1;
				if (selection == browseIndex)
				{
					ChooseVoiceModel(window);
					RefreshVoiceModelDropdown();
				}
				else if (selection > 0 && selection <= static_cast<int>(g_availableVoiceModels.size()))
				{
					const std::wstring modelPath = g_availableVoiceModels[static_cast<size_t>(selection - 1)];
					const std::wstring configPath = modelPath + L".json";
					if (GetFileAttributesW(configPath.c_str()) == INVALID_FILE_ATTRIBUTES)
					{
						MessageBoxW(window, L"This model's matching .onnx.json file is missing.",
							L"Piper voice files missing", MB_OK | MB_ICONERROR);
					}
					else
					{
						g_voiceModelPath = modelPath;
						SaveSettings(window);
						UpdateSpeechEngineLabel();
						SetStatus(L"Local Piper voice ready.");
						UpdateCharacterCount();
					}
				}
			}
			return 0;
		case FfmpegButtonId:
			ChooseFfmpeg(window);
			return 0;
		case ImagesButtonId:
			ChooseStockImages(window);
			UpdateVideoButtons();
			return 0;
		case BackgroundAudioButtonId:
			ChooseBackgroundAudio(window);
			return 0;
		case KokoroSetupButtonId:
			if (SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0) == KinyarwandaEngineSelection)
				InstallKinyarwanda(window);
			else InstallKokoro(window, false);
			return 0;
		case WhisperSetupButtonId:
			InstallWhisper(window);
			return 0;
		case SpeechEngineComboId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				g_speechEngineSelection = static_cast<DWORD>(SendMessageW(g_speechEngineCombo, CB_GETCURSEL, 0, 0));
				SaveSettings(window);
				UpdateSpeechEngineLabel();
				UpdatePodcastControls();
				UpdateCharacterCount();
			}
			return 0;
		case PodcastModeId:
			if (HIWORD(wParam) == BN_CLICKED)
			{
				g_podcastMode = SendMessageW(g_podcastModeCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
				UpdatePodcastControls();
				UpdateSpeechEngineLabel();
				UpdatePodcastControls();
				LayoutControls(window);
				SaveSettings(window);
				UpdateCharacterCount();
				SetStatus(g_podcastMode
					? L"Podcast mode: use Host:/Guest: lines. Add [pause: 1.5] between turns for a custom pause (0-10 seconds)."
					: L"Podcast mode off. The selected voice will read the whole script.");
			}
			return 0;
		case HostVoiceComboId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				g_hostVoiceSelection = static_cast<DWORD>(SendMessageW(g_hostVoiceCombo, CB_GETCURSEL, 0, 0));
				SaveSettings(window);
				UpdateVideoButtons();
			}
			return 0;
		case GuestVoiceComboId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				g_guestVoiceSelection = static_cast<DWORD>(SendMessageW(g_guestVoiceCombo, CB_GETCURSEL, 0, 0));
				SaveSettings(window);
				UpdateVideoButtons();
			}
			return 0;
		case HostEngineComboId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				g_hostEngineSelection = static_cast<DWORD>(SendMessageW(g_hostEngineCombo, CB_GETCURSEL, 0, 0));
				UpdatePodcastControls();
				SaveSettings(window);
				UpdateCharacterCount();
			}
			return 0;
		case GuestEngineComboId:
			if (HIWORD(wParam) == CBN_SELCHANGE)
			{
				g_guestEngineSelection = static_cast<DWORD>(SendMessageW(g_guestEngineCombo, CB_GETCURSEL, 0, 0));
				UpdatePodcastControls();
				SaveSettings(window);
				UpdateCharacterCount();
			}
			return 0;
		case PreviewVideoButtonId:
			PreviewYouTubeVideo(window);
			return 0;
		case VideoButtonId:
			GenerateYouTubeVideo(window);
			return 0;
		case IDM_CREATE_VIDEO:
			GenerateYouTubeVideo(window);
			return 0;
		case IDM_CREATE_VERTICAL_VIDEO:
			GenerateVerticalVideo(window);
			return 0;
		case IDM_CREATE_SHORT_HIGHLIGHT:
			GenerateShortHighlight(window);
			return 0;
		case IDM_PREVIEW_VIDEO:
			PreviewYouTubeVideo(window);
			return 0;
		case PreviewButtonId:
			if (!g_lastAudioPath.empty() && !PlaySoundW(g_lastAudioPath.c_str(), nullptr, SND_FILENAME | SND_ASYNC))
			{
				MessageBoxW(window, L"Windows could not play the generated WAV file.", L"Playback failed", MB_OK | MB_ICONERROR);
			}
			return 0;
		case CancelButtonId:
			CancelRunningTasks(window);
			return 0;
		case ClearButtonId:
			SetWindowTextW(g_editor, L"");
			SetStatus(L"Text cleared. Type or paste text to begin.");
			SetFocus(g_editor);
			return 0;
		case IDM_DOWNLOAD_PIPER:
			DownloadPiper(window);
			return 0;
		case IDM_DOWNLOAD_AMY:
			DownloadVoiceModel(window, L"en_US-amy-medium", L"en/en_US/amy/medium/en_US-amy-medium", 50ULL * 1024 * 1024);
			return 0;
		case IDM_DOWNLOAD_LESSAC:
			DownloadVoiceModel(window, L"en_US-lessac-medium", L"en/en_US/lessac/medium/en_US-lessac-medium", 50ULL * 1024 * 1024);
			return 0;
		case IDM_DOWNLOAD_LESSAC_HIGH:
			DownloadVoiceModel(window, L"en_US-lessac-high", L"en/en_US/lessac/high/en_US-lessac-high", 113895201);
			return 0;
		case IDM_DOWNLOAD_LJSPEECH_HIGH:
			DownloadVoiceModel(window, L"en_US-ljspeech-high", L"en/en_US/ljspeech/high/en_US-ljspeech-high", 114199011);
			return 0;
		case IDM_DOWNLOAD_LIBRITTS_HIGH:
			DownloadVoiceModel(window, L"en_US-libritts-high", L"en/en_US/libritts/high/en_US-libritts-high", 136673811);
			return 0;
		case IDM_DOWNLOAD_FFMPEG:
			DownloadFfmpeg(window);
			return 0;
		case IDM_INSTALL_KOKORO:
			InstallKokoro(window, false);
			return 0;
		case IDM_INSTALL_KINYARWANDA:
			InstallKinyarwanda(window);
			return 0;
		case IDM_INSTALL_KOKORO_OPENVINO:
			InstallKokoro(window, true, 1);
			return 0;
		case IDM_INSTALL_KOKORO_OPENVINO_FP16:
			InstallKokoro(window, true, 2);
			return 0;
		case IDM_INSTALL_WHISPER:
			InstallWhisper(window);
			return 0;
		case IDM_GET_PIPER:
			DownloadPiper(window);
			return 0;
		case IDM_GET_VOICES:
			if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open",
				L"https://huggingface.co/rhasspy/piper-voices", nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
			{
				MessageBoxW(window, L"Could not open the Piper voice catalog in your browser.", L"Piper voice models", MB_OK | MB_ICONERROR);
			}
			return 0;
		case IDM_BROWSE_COMMONS:
			if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open",
				L"https://commons.wikimedia.org/wiki/Special:MediaSearch?type=image", nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
			{
				MessageBoxW(window, L"Could not open Wikimedia Commons in your browser.", L"Stock images", MB_OK | MB_ICONERROR);
			}
			return 0;
		case IDM_ABOUT:
			DialogBox(g_instance, MAKEINTRESOURCE(IDD_ABOUTBOX), window, About);
			return 0;
		case IDM_NEW_PROJECT:
			NewProject(window);
			return 0;
		case IDM_TEMPLATE_NARRATION:
			InsertScriptTemplate(window, false);
			return 0;
		case IDM_TEMPLATE_PODCAST:
			InsertScriptTemplate(window, true);
			return 0;
		case IDM_TEMPLATE_SONG_LYRICS:
			InsertSongLyricsTemplate(window);
			return 0;
		case IDM_EXPORT_LYRICS:
			ExportLyrics(window);
			return 0;
		case IDM_GENERATE_SUNG_SONG:
			GenerateSungSong(window);
			return 0;
		case IDM_TIMELINE_EDITOR:
			EditTimeline(window);
			return 0;
		case IDM_INSTALL_SINGING_ENGINE:
			DownloadSingingEngine(window);
			return 0;
		case IDM_SELECT_SINGING_ENGINE:
			ConfigureSingingEngine(window);
			return 0;
		case IDM_PRESET_SLOW_CLEAR:
			ApplySpeakingPreset(window, -1);
			return 0;
		case IDM_PRESET_NATURAL:
			ApplySpeakingPreset(window, 0);
			return 0;
		case IDM_PRESET_BRISK:
			ApplySpeakingPreset(window, 1);
			return 0;
		case IDM_SAVE_PROJECT:
			SaveProject(window);
			return 0;
		case IDM_OPEN_PROJECT:
			LoadProject(window);
			return 0;
		case IDM_EDIT_CAPTIONS:
			EditLastCaptions(window);
			return 0;
		case IDM_PREVIEW_VOICE:
			PreviewSelectedVoice(window);
			return 0;
		case IDM_VIDEO_FORMAT:
			SetVideoFormat(window);
			return 0;
		case IDM_SCENE_TIMING:
			SetManualSceneTiming(window);
			return 0;
		case IDM_QUEUE_EXPORT:
			AddVideoExportToQueue(window);
			return 0;
		case IDM_START_QUEUE:
			StartQueuedExports(window);
			return 0;
		case IDM_CLEAR_QUEUE:
			if (!g_exportQueueRunning)
			{
				g_exportQueue.clear();
				g_exportQueueIndex = 0;
				SetStatus(L"Export queue cleared.");
			}
			return 0;
		case IDM_AUDIO_FINISHING:
			ConfigureAudioFinishing(window);
			return 0;
		case IDM_EXIT:
			SendMessageW(window, WM_CLOSE, 0, 0);
			return 0;
		default:
			return DefWindowProcW(window, message, wParam, lParam);
		}
	case WM_HSCROLL:
		if (reinterpret_cast<HWND>(lParam) == g_rateSlider)
		{
			const int rate = static_cast<int>(SendMessageW(g_rateSlider, TBM_GETPOS, 0, 0));
			wchar_t label[64]{};
			if (rate == 0)
			{
				wcscpy_s(label, L"Normal");
			}
			else
			{
				swprintf_s(label, L"%s (%+d)", rate < 0 ? L"Slower" : L"Faster", rate);
			}
			SetWindowTextW(g_rateValue, label);
		}
		return 0;
	case WM_CLOSE:
		SaveAutosave();
		if (g_voiceDownloadRunning || g_ffmpegSetupRunning || g_kokoroSetupRunning || g_whisperSetupRunning || g_audioGenerationRunning || g_videoGenerationRunning || g_exportQueueRunning)
		{
			MessageBoxW(window, L"Please wait for the current download or generation task to finish before closing the app.",
				L"Task in progress", MB_OK | MB_ICONINFORMATION);
			return 0;
		}
		return DefWindowProcW(window, message, wParam, lParam);
	case WM_DESTROY:
		ShutdownParallelEncodingWorkers();
		KillTimer(window, AudioProgressTimerId);
		KillTimer(window, AutosaveTimerId);
		PlaySoundW(nullptr, nullptr, 0);
		if (!g_voicePreviewPath.empty()) DeleteFileW(g_voicePreviewPath.c_str());
		if (g_uiFont)
		{
			DeleteObject(g_uiFont);
		}
		if (g_headingFont)
		{
			DeleteObject(g_headingFont);
		}
		if (g_titleFont)
		{
			DeleteObject(g_titleFont);
		}
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, wParam, lParam);
}
}

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previousInstance, LPWSTR commandLine, int showCommand)
{
	UNREFERENCED_PARAMETER(previousInstance);
	UNREFERENCED_PARAMETER(commandLine);

	wchar_t title[100]{};
	wchar_t className[100]{};
	LoadStringW(instance, IDS_APP_TITLE, title, ARRAYSIZE(title));
	LoadStringW(instance, IDC_AUDIOMAKE, className, ARRAYSIZE(className));
	if (!RegisterMainClass(instance, className) || !InitializeWindow(instance, showCommand, title, className))
	{
		MessageBoxW(nullptr, L"The application window could not be initialized.", L"audio make", MB_OK | MB_ICONERROR);
		return 1;
	}

	HACCEL accelerators = LoadAccelerators(instance, MAKEINTRESOURCE(IDC_AUDIOMAKE));
	MSG message{};
	while (GetMessageW(&message, nullptr, 0, 0) > 0)
	{
		if (!TranslateAcceleratorW(message.hwnd, accelerators, &message))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
	}
	return static_cast<int>(message.wParam);
}
