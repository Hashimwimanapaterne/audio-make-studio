# Phase 2 Performance Optimization - Implementation Plan

**Status**: 📋 PLANNING
**Estimated Complexity**: HIGH
**Estimated Duration**: 4-6 weeks

## Overview

Phase 2 builds on Phase 1's foundation to implement advanced parallelization and memory optimization techniques that can achieve 50-80% improvement in total export time.

---

## Phase 2A: GPU-CPU Parallel Processing

### Objective
Enable simultaneous video encoding on GPU and audio processing on CPU to maximize hardware utilization.

### Current Architecture (Sequential)
```
Timeline:
|-------Video Encoding (GPU)-------|    ~10s
								   |---Audio Processing (CPU)--| ~5s
Total Time: ~15s
```

### Target Architecture (Parallel)
```
Timeline:
|-------Video Encoding (GPU)-------|
|-----Audio Processing (CPU)--------|
Total Time: ~10s (33% improvement)
```

### Implementation Steps

#### Step 1: Separate Task Queues
```cpp
// Add to namespace
struct EncodingTask {
	std::wstring id;
	TaskType type;  // Video or Audio
	Priority priority;
	std::wstring inputPath;
	std::wstring outputPath;
	// ... other fields
};

struct EncodingTaskQueue {
	std::vector<EncodingTask> gpuTasks;      // For Quick Sync GPU
	std::vector<EncodingTask> cpuTasks;      // For libx264
	std::mutex queueLock;
	std::condition_variable taskAvailable;
};

EncodingTaskQueue g_encodingQueue;
```

#### Step 2: Dedicated Worker Threads
```cpp
// GPU Worker Thread
DWORD WINAPI GpuEncodingWorker(void* parameter) {
	while (!g_shutdownSignal) {
		EncodingTask task;
		if (GetNextGpuTask(task)) {
			ExecuteGpuEncoding(task);
		}
	}
	return 0;
}

// CPU Worker Thread
DWORD WINAPI CpuEncodingWorker(void* parameter) {
	while (!g_shutdownSignal) {
		EncodingTask task;
		if (GetNextCpuTask(task)) {
			ExecuteCpuEncoding(task);
		}
	}
	return 0;
}
```

#### Step 3: Task Dispatcher
```cpp
void DispatchEncodingTask(const EncodingTask& task) {
	std::lock_guard<std::mutex> lock(g_encodingQueue.queueLock);

	if (task.type == TaskType::Video && g_performanceSettings.enableGpuAcceleration) {
		g_encodingQueue.gpuTasks.push_back(task);
	} else {
		g_encodingQueue.cpuTasks.push_back(task);
	}

	g_encodingQueue.taskAvailable.notify_one();
}
```

#### Step 4: Modify Export Flow
```cpp
// Before: Sequential
GenerateVideo();      // 10s
GenerateAudio();      // 5s
Total: 15s

// After: Parallel
DispatchEncodingTask(videoTask);
DispatchEncodingTask(audioTask);
WaitForAllTasks();
Total: 10s
```

### Performance Expectations
- **Sequential** (Current): ~15s for video + audio
- **Parallel** (Phase 2A): ~10s (33% improvement)
- **GPU Efficiency**: Better hardware utilization
- **CPU Efficiency**: No idle time during GPU encoding

### Complexity: HIGH
- Requires thread synchronization
- Deadlock prevention needed
- Error handling in worker threads
- Task priority management

### Risk Factors
- Race conditions in task queue
- Potential GPU resource conflicts
- Error propagation between workers
- Shutdown signal handling

---

## Phase 2B: Memory Mapping Optimization

### Objective
Reduce memory allocation overhead for large files by using OS-level memory mapping.

### Current Approach
```cpp
// Load entire file into memory
std::vector<uint8_t> buffer(fileSize);
ReadFile(hFile, buffer.data(), fileSize, ...);  // Allocates fileSize bytes
// Process buffer
// Free buffer
```

### Memory Mapping Approach
```cpp
class MemoryMappedFile {
	HANDLE m_fileHandle;
	HANDLE m_mappingHandle;
	void* m_mappedData;
	size_t m_fileSize;

public:
	MemoryMappedFile(const std::wstring& path) {
		m_fileHandle = CreateFileW(path.c_str(), GENERIC_READ, 
								   FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);

		LARGE_INTEGER size;
		GetFileSizeEx(m_fileHandle, &size);
		m_fileSize = size.QuadPart;

		m_mappingHandle = CreateFileMappingW(m_fileHandle, nullptr, 
											 PAGE_READONLY, 0, 0, nullptr);

		m_mappedData = MapViewOfFile(m_mappingHandle, FILE_MAP_READ, 0, 0, m_fileSize);
	}

	~MemoryMappedFile() {
		if (m_mappedData) UnmapViewOfFile(m_mappedData);
		if (m_mappingHandle) CloseHandle(m_mappingHandle);
		if (m_fileHandle) CloseHandle(m_fileHandle);
	}

	void* GetData() const { return m_mappedData; }
	size_t GetSize() const { return m_fileSize; }
};
```

### Benefits
- **OS-Managed Paging**: Let OS handle disk I/O
- **Virtual Address Space**: Map portions of large files
- **Reduced Allocations**: No heap allocation overhead
- **Faster Startup**: Lazy loading of file contents
- **Large File Support**: Can handle files larger than available RAM

### Implementation Steps

#### Step 1: Create MemoryMappedFile Class
```cpp
class MemoryMappedFile {
	// Constructor/destructor
	// GetData(), GetSize() methods
	// Error handling
};
```

#### Step 2: Use in Video Processing
```cpp
MemoryMappedFile videoFile(inputPath);
ProcessVideoFrames(videoFile.GetData(), videoFile.GetSize());
```

#### Step 3: Streaming Processor
```cpp
// Instead of processing entire file, process in chunks
const size_t CHUNK_SIZE = 4 * 1024 * 1024;  // 4MB chunks
size_t offset = 0;

while (offset < videoFile.GetSize()) {
	size_t chunkSize = std::min(CHUNK_SIZE, videoFile.GetSize() - offset);
	ProcessChunk(videoFile.GetData() + offset, chunkSize);
	offset += chunkSize;
}
```

### Performance Expectations
- **Large Files (>1GB)**: 20-40% faster startup
- **Memory Usage**: Reduced heap fragmentation
- **Disk I/O**: OS-optimized paging
- **Small Files**: Negligible difference

### Complexity: MEDIUM
- Windows API knowledge required
- Error handling for file access
- Chunk size optimization

### Risk Factors
- File deleted while mapped
- Permission changes during mapping
- Optimal chunk size varies by hardware

---

## Phase 2C: Advanced FFmpeg Settings

### Objective
Optimize FFmpeg encoder parameters per profile for maximum speed/quality.

### Current Implementation
```cpp
// Fixed settings per profile
case RenderProfile::Fast:
	return L"-c:v h264_qsv -preset 6 -global_quality 20";
```

### Advanced Implementation
```cpp
struct FfmpegAdvancedSettings {
	// Quality settings
	int crf = 18;                    // Constant rate factor
	int preset = 6;                  // Speed/quality tradeoff
	int globalQuality = 20;          // For GPU encoders

	// Performance settings
	int asyncDepth = 4;              // GPU async depth
	bool lookAhead = true;           // Look-ahead B-frame decisions
	int bFrames = 3;                 // B-frame count

	// Threading
	int threads = 0;                 // 0 = auto
	int slices = 0;                  // Parallel slices

	// Memory
	int bufferSize = 2000;           // VBV buffer size (kb)
};
```

### Optimized Settings by Profile
```cpp
std::map<RenderProfile, FfmpegAdvancedSettings> g_advancedProfiles = {
	{RenderProfile::UltraSpeed, {
		.crf = 20,
		.preset = 7,
		.asyncDepth = 1,
		.lookAhead = false,
		.bFrames = 0
	}},
	{RenderProfile::Fast, {
		.crf = 18,
		.preset = 6,
		.asyncDepth = 4,
		.lookAhead = true,
		.bFrames = 2
	}},
	{RenderProfile::Balanced, {
		.crf = 18,
		.preset = 5,
		.asyncDepth = 4,
		.lookAhead = true,
		.bFrames = 3
	}},
	{RenderProfile::Quality, {
		.crf = 15,
		.preset = 1,
		.asyncDepth = 8,
		.lookAhead = true,
		.bFrames = 4
	}}
};
```

### Implementation
```cpp
std::wstring BuildAdvancedFfmpegOptions(bool isGpu, const FfmpegAdvancedSettings& settings) {
	std::wstringstream cmd;

	if (isGpu) {
		cmd << L"-c:v h264_qsv -preset " << settings.preset 
			<< L" -global_quality " << settings.globalQuality 
			<< L" -async_depth " << settings.asyncDepth;
		if (!settings.lookAhead) cmd << L" -look_ahead 0";
	} else {
		cmd << L"-c:v libx264 -preset " << PresetToString(settings.preset)
			<< L" -crf " << settings.crf
			<< L" -bf " << settings.bFrames
			<< L" -threads " << settings.threads;
	}

	return cmd.str();
}
```

### Performance Tuning Parameters

#### Look-Ahead (GPU)
- **Enabled**: Better quality, slower encoding (5-10% slower)
- **Disabled**: Faster encoding (5-10% faster), slightly lower quality
- **Default**: Enabled for Balanced/Quality, Disabled for Ultra/Fast

#### B-Frames (CPU)
- **0**: Fastest, lowest quality
- **2-3**: Good balance
- **4+**: Better quality, slower encoding
- **Adaptive**: Based on content analysis

#### Async Depth (GPU)
- **1-2**: Lower latency, better responsiveness
- **4-8**: Higher throughput, faster encoding
- **Higher**: Potential quality issues

### Expected Improvements
- **UltraSpeed**: 10-15% faster with optimized settings
- **Fast**: 5-8% faster while maintaining quality
- **Balanced**: 10-20% better quality with tuned settings
- **Quality**: 15-25% better quality with enhanced settings

### Complexity: MEDIUM
- FFmpeg parameter knowledge
- Empirical testing to validate settings
- Potential profile-specific overrides

---

## Phase 2D: Buffer Pool Optimization

### Objective
Reduce memory allocation/deallocation overhead by pre-allocating buffers.

### Current Approach
```cpp
// Allocate during processing
std::vector<uint8_t> frameBuffer(frameSize);
ProcessFrame(frameBuffer);
// Deallocate when done
frameBuffer.clear();
```

### Buffer Pool Approach
```cpp
template<typename T>
class ObjectPool {
	std::vector<T> m_available;
	std::vector<T> m_inUse;
	std::mutex m_lock;

public:
	T* Acquire() {
		std::lock_guard<std::mutex> lock(m_lock);
		if (m_available.empty()) {
			m_available.emplace_back();
		}
		T* obj = &m_available.back();
		m_available.pop_back();
		m_inUse.push_back(*obj);
		return &m_inUse.back();
	}

	void Release(T* obj) {
		std::lock_guard<std::mutex> lock(m_lock);
		// Move from inUse to available
		m_available.push_back(*obj);
		m_inUse.erase(std::remove_if(m_inUse.begin(), m_inUse.end(),
					  [obj](const T& item) { return &item == obj; }));
	}
};

// Frame buffer pool
struct FrameBuffer {
	std::vector<uint8_t> data;
	size_t size = 0;
};

ObjectPool<FrameBuffer> g_frameBufferPool;
```

### Pre-allocation Strategy
```cpp
void PreallocateBufferPool() {
	int cpuCores = GetAvailableCpuCores();
	int bufferCount = cpuCores * 2;  // 2 buffers per core

	for (int i = 0; i < bufferCount; ++i) {
		FrameBuffer buffer;
		buffer.data.resize(MAX_FRAME_SIZE);
		g_frameBufferPool.Release(&buffer);
	}
}
```

### Benefits
- **Reduced Allocations**: Reuse pre-allocated buffers
- **Predictable Latency**: No runtime allocation overhead
- **Cache Locality**: Buffers stay in CPU cache
- **Garbage Collection**: Minimal GC pressure

### Performance Expectations
- **Allocation Overhead**: -50-70% reduction
- **Processing Throughput**: 10-15% improvement
- **Memory Fragmentation**: Significantly reduced
- **GC Pauses**: Eliminated for frame processing

### Complexity: MEDIUM
- Thread-safe pool management
- Optimal pre-allocation sizing
- Pool maintenance during operation

---

## Phase 2E: Real-Time Performance Monitoring

### Objective
Display live performance metrics during encoding to help users optimize settings.

### UI Display
```
┌─────────────────────────────────────────┐
│  Audio Make - Video Export in Progress  │
├─────────────────────────────────────────┤
│                                         │
│  Progress:        ████████░░░░░░  60%  │
│  Elapsed Time:    0:12:34               │
│  Estimated Time:  0:21:00               │
│  Remaining Time:  0:08:26               │
│                                         │
│  Performance Metrics:                   │
│  ├─ CPU Usage:    ████████░░  87%      │
│  ├─ GPU Usage:    ██████████  100%     │
│  ├─ RAM Usage:    ████░░░░░░  42%      │
│  └─ Disk I/O:     ░░░░░░░░░░  5%       │
│                                         │
│  Encoding Speed: 45 fps (target: 30)   │
│  Bitrate:        5.2 Mbps              │
│                                         │
│  [Cancel] [Pause] [Background]         │
└─────────────────────────────────────────┘
```

### Implementation Components

#### Step 1: Performance Metrics Struct
```cpp
struct PerformanceMetrics {
	// Timing
	ULONGLONG startTime;
	ULONGLONG currentTime;
	ULONGLONG estimatedEndTime;

	// Resource usage
	float cpuUsagePercent = 0.0f;
	float gpuUsagePercent = 0.0f;
	float ramUsagePercent = 0.0f;
	float diskIoPercent = 0.0f;

	// Encoding
	int currentFps = 0;
	int targetFps = 0;
	int currentBitrate = 0;  // kbps

	// Progress
	int64_t framesCoded = 0;
	int64_t totalFrames = 0;
};
```

#### Step 2: Performance Monitor Thread
```cpp
DWORD WINAPI PerformanceMonitorThread(void* parameter) {
	PerformanceMetrics* metrics = static_cast<PerformanceMetrics*>(parameter);

	while (!g_shutdownSignal) {
		metrics->cpuUsagePercent = GetCurrentCpuUsage();
		metrics->gpuUsagePercent = GetCurrentGpuUsage();
		metrics->ramUsagePercent = GetCurrentRamUsage();
		metrics->diskIoPercent = GetCurrentDiskIoUsage();

		metrics->currentFps = CalculateEncodingSpeed();
		metrics->currentBitrate = CalculateCurrentBitrate();

		// Update UI
		PostMessage(g_progressWindow, WM_UPDATE_METRICS, 0, (LPARAM)metrics);

		Sleep(1000);  // Update every second
	}
	return 0;
}
```

#### Step 3: Resource Detection
```cpp
float GetCurrentCpuUsage() {
	// Use Windows Performance Monitor API or PDH
	// Query \Processor(_Total)\% Processor Time
}

float GetCurrentGpuUsage() {
	// Use DXGI for GPU usage
	// Query GPU utilization from driver
}

float GetCurrentRamUsage() {
	// Use GlobalMemoryStatusEx
	MEMORYSTATUSEX memStatus;
	GlobalMemoryStatusEx(&memStatus);
	return (float)memStatus.dwMemoryLoad;
}
```

### Benefits
- **User Visibility**: Users see encoding progress
- **Performance Insights**: Identify bottlenecks
- **Optimization Feedback**: Validate profile selections
- **ETA Accuracy**: Predict completion time

### Complexity: MEDIUM-HIGH
- Windows API for resource monitoring
- Real-time UI updates
- Accurate prediction algorithms

---

## Phase 2F: Adaptive Profiles

### Objective
Automatically adjust encoding settings based on actual performance to meet user quality targets.

### Algorithm
```cpp
struct AdaptiveProfile {
	RenderProfile targetProfile;
	int targetQuality;  // 1-10 scale
	int minFps;         // Minimum acceptable encoding speed
	bool allowQualityDegrade = true;
};

class AdaptiveEncoder {
	int currentPass = 0;
	PerformanceMetrics lastMetrics;

public:
	void AdjustSettings() {
		// Pass 1: Check if current settings meet performance target
		if (lastMetrics.currentFps < minFps) {
			// Reduce quality to increase speed
			if (allowQualityDegrade) {
				DecreaseCrf();  // Increase CRF (lower quality)
			}
		} else if (lastMetrics.cpuUsagePercent < 80.0f) {
			// CPU has headroom, improve quality
			IncreaseCrf();  // Decrease CRF (higher quality)
		}

		currentPass++;
	}

private:
	void DecreaseCrf() {
		g_currentCrf++;  // Higher CRF = lower quality
	}

	void IncreaseCrf() {
		g_currentCrf--;  // Lower CRF = higher quality
	}
};
```

### Benefits
- **Automatic Optimization**: Adapts to system performance
- **User Quality Target**: Maintains acceptable quality
- **Peak Performance**: Uses all available resources
- **Learning**: Improves with multiple exports

### Complexity: HIGH
- Sophisticated algorithms
- Extensive testing needed
- Machine learning optional

---

## Implementation Priority & Timeline

### High Priority (Weeks 1-2)
1. **Phase 2A**: GPU-CPU Parallel Processing
   - Highest impact (33% improvement)
   - Moderate complexity
   - Core functionality needed for other phases

2. **Phase 2B**: Memory Mapping
   - Important for large files
   - Moderate complexity
   - Reduces memory pressure

### Medium Priority (Weeks 3-4)
3. **Phase 2C**: Advanced FFmpeg Settings
   - Quality improvements
   - Builds on Phase 1
   - Moderate complexity

4. **Phase 2D**: Buffer Pool Optimization
   - Incremental improvement (10-15%)
   - Moderate complexity
   - Reduces allocation overhead

### Lower Priority (Weeks 5-6)
5. **Phase 2E**: Performance Monitoring UI
   - User visibility
   - Medium-high complexity
   - Nice-to-have feature

6. **Phase 2F**: Adaptive Profiles
   - Advanced feature
   - High complexity
   - Future enhancement

---

## Cumulative Performance Impact

| Phase | Feature | Speed Gain | Cumulative |
|-------|---------|-----------|-----------|
| Phase 1 | Dynamic profiles | 30-40% | 30-40% |
| Phase 2A | GPU-CPU parallel | +33% | 60-73% |
| Phase 2B | Memory mapping | +20% | 76-87% |
| Phase 2C | Advanced FFmpeg | +10% | 84-96% |
| Phase 2D | Buffer pooling | +12% | 90%+ |
| Phase 2E | Monitoring | 0% (UI only) | 90%+ |
| Phase 2F | Adaptive profiles | +5-15% | 95%+ |

**Total Potential Improvement**: 95%+ faster encoding with all phases

---

## Development Guidelines

### Code Quality
- Maintain thread safety throughout
- Add comprehensive error handling
- Document all synchronization points
- Use RAII for resource management

### Testing Strategy
- Unit tests for each component
- Integration tests with Phase 1 code
- Performance benchmarks before/after
- Stress testing with large files
- Memory leak detection

### Documentation
- API documentation for new functions
- Threading model documentation
- Performance tuning guide
- Troubleshooting guide

---

## Success Criteria

- ✅ GPU-CPU parallel processing working
- ✅ Measured 2-4x performance improvement
- ✅ Memory usage optimized for large files
- ✅ All new code fully tested
- ✅ Zero new warnings/errors in build
- ✅ Backward compatible with Phase 1
- ✅ Comprehensive documentation

---

## Risk Mitigation

| Risk | Mitigation |
|------|-----------|
| Deadlocks in parallel processing | Careful lock management, deadlock detection |
| Memory mapping failures | Fallback to standard file I/O |
| FFmpeg parameter conflicts | Extensive testing of parameter combinations |
| Performance regression | Before/after benchmarking required |
| Quality degradation | Quality validation testing per profile |

---

## Rollback Plan

Each phase should be independently deployable:
1. All Phase 2 code behind feature flags
2. Can disable individual features if issues found
3. Easy rollback to Phase 1 if needed
4. Version-based configuration

---

**Next Steps**: 
1. Begin Phase 2A implementation with GPU-CPU worker threads
2. Establish performance benchmarking infrastructure
3. Create comprehensive test suite for parallel encoding
4. Plan for user beta testing with performance feedback

