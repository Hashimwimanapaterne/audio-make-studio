# Audio Make - Maximum Performance Optimization Plan

**Objective**: Maximize resource utilization (RAM, CPU, GPU) for fastest generation and export speeds

**Current State**:
- Video encoding uses: h264_qsv (GPU) with preset 5, global quality 18 OR libx264 (CPU) with preset medium, crf 18
- Single-threaded video generation workflow
- Sequential processing (one video/audio at a time)
- No GPU-CPU parallel processing during video generation
- Limited RAM utilization (no large batch processing)

---

## Optimization Strategy

### 1. FFmpeg Encoding Optimization

#### Current Settings
```
GPU (Quick Sync): -c:v h264_qsv -preset 5 -global_quality 18
CPU: -c:v libx264 -preset medium -crf 18
```

#### Optimized Settings

**For Maximum Speed (Performance Mode)**:
```
GPU (Quick Sync - H.264):
  -c:v h264_qsv 
  -preset 7              # (fastest)
  -global_quality 23     # (lower = better, but speed trade-off)
  -look_ahead 0          # (disable look-ahead for speed)
  -a53cc 0              # (disable captions parsing)
  -async_depth 1        # (reduce latency)

GPU (H.265 HEVC - if available):
  -c:v hevc_qsv
  -preset 7
  -global_quality 23
  -look_ahead 0
  -async_depth 1

CPU (High-performance mode):
  -c:v libx264
  -preset ultrafast     # (new: ultrafast instead of medium)
  -crf 20               # (adjust quality)
  -threads 0            # (use all CPU cores)
  -stitched_sp 0        # (disable sliced processing overhead)
```

**For Balanced Speed/Quality (Default Mode)**:
```
GPU (Quick Sync - H.264):
  -c:v h264_qsv
  -preset 6
  -global_quality 20

CPU (Balanced):
  -c:v libx264
  -preset fast
  -crf 18
  -threads 0
```

**For Maximum Quality (Rendering Mode)**:
```
GPU (Quick Sync - H.264):
  -c:v h264_qsv
  -preset 1
  -global_quality 15

CPU (High Quality):
  -c:v libx264
  -preset slow
  -crf 15
  -threads 0
```

### 2. CPU Optimization

#### Thread Priority & Affinity
```cpp
// Boost process priority
SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);

// Increase thread priority for rendering
SetThreadPriority(renderThread, THREAD_PRIORITY_ABOVE_NORMAL);

// Assign threads to specific CPU cores (spread across all cores)
SetThreadAffinityMask(kokoroThread, kokoroCoreMask);
SetThreadAffinityMask(ffmpegThread, ffmpegCoreMask);
SetThreadAffinityMask(ffprobeThread, ffprobeCoreMask);
```

#### Multi-Core Utilization
- FFmpeg: Enable all CPU core usage with `-threads 0`
- Kokoro: Already uses NumPy which supports multi-threading
- Python: Use thread pool for parallel voice processing

### 3. GPU Optimization

#### Hardware Acceleration Options
```
Priority 1: NVIDIA CUDA (fastest)
  -hwaccel cuda
  -hwaccel_output_format cuda
  -c:v h264_cuvid / hevc_cuvid (decode)
  -c:v h264_nvenc / hevc_nvenc (encode)

Priority 2: Intel Quick Sync
  -hwaccel qsv
  -c:v h264_qsv / hevc_qsv

Priority 3: AMD VCE / RDNA
  -hwaccel dxva2 / d3d11va
  -c:v h264_amf / hevc_amf

Fallback: CPU with all cores
```

#### Memory Optimization
- Use GPU memory for video frames (reduce PCIe transfer)
- Implement frame caching on GPU
- Pre-allocate GPU buffers

### 4. RAM Optimization

#### Current Usage
- VideoScene structs for each scene
- FFmpeg command buffer
- Audio/video frame buffers

#### Optimizations
```cpp
// Use memory-mapped files for large video files
HANDLE mappedFile = CreateFileMappingW(videoFile, nullptr, PAGE_READONLY, ...);

// Implement streaming rather than full buffering
// Pre-allocate memory pools
std::vector<std::vector<uint8_t>> frameBufferPool(bufferCount);

// Use memory compression for scene data
// Implement LRU cache for processed frames
```

### 5. Parallel Processing

#### GPU-CPU Parallel Workflow
```
Timeline:
 ├─ FFmpeg decode (GPU)
 ├─ Audio processing (CPU cores 0-4)
 ├─ Video filter (GPU cores 0-7)
 ├─ Audio mixing (CPU cores 4-8)
 ├─ Video encode (GPU)
 └─ File write (I/O thread)
```

#### Queue Management
```cpp
struct ProcessingPipeline
{
	// Multiple encode jobs simultaneously if resources allow
	std::queue<VideoExportTask> pendingTasks;
	std::vector<HANDLE> workerThreads;  // One per CPU core

	// GPU command queue for concurrent operations
	ComPtr<ID3D11DeviceContext> gpuContext;
};
```

### 6. Settings Configuration

#### Add Render Profile Selection
```
[Performance Profiles]
├─ Ultra Speed
│  ├─ Codec: H.264 QSV (GPU)
│  ├─ Preset: 7 (fastest)
│  ├─ Quality: 23 (lower)
│  ├─ CPU Threads: Max
│  └─ GPU: Enabled
│
├─ Fast (Default)
│  ├─ Codec: H.264 QSV or H.264 libx264
│  ├─ Preset: 6/fast
│  ├─ Quality: 20/18 (balanced)
│  ├─ CPU Threads: Max
│  └─ GPU: Enabled
│
├─ Balanced
│  ├─ Codec: H.264 QSV or H.264 libx264
│  ├─ Preset: 5/medium
│  ├─ Quality: 18 (default)
│  └─ GPU: Enabled
│
└─ Quality
   ├─ Codec: H.264 QSV or H.264 libx264
   ├─ Preset: 1/slow
   ├─ Quality: 15 (highest)
   └─ GPU: Enabled
```

### 7. Batch Processing Enhancement

#### Multiple Exports Simultaneously
```cpp
// Queue multiple exports
std::vector<QueuedVideoExport> exports;
// System should handle ALL available resources for each job

// If single task: use all cores/GPU
// If multiple tasks: distribute resources smartly
//   - 2 tasks: each gets 50% of resources
//   - 4 tasks: each gets 25% of resources
//   etc.
```

### 8. I/O Optimization

#### File Operations
```cpp
// Use large buffer sizes
const size_t BUFFER_SIZE = 16 * 1024 * 1024;  // 16 MB

// Async file I/O
OVERLAPPED asyncWrite = {};
WriteFileEx(outputFile, data, size, &asyncWrite, ...);

// Use SSD for temp files
// Memory mapping for input files
// Pre-create output file (zeros space)
```

---

## Implementation Priority

### Phase 1: Critical (High Impact, Medium Effort)
1. ✅ Optimize FFmpeg encoder settings
   - Change CPU preset from "medium" to "ultrafast"
   - Adjust quality parameters for speed
   - Implement preset selection (Ultra Speed / Fast / Balanced / Quality)

2. ✅ CPU thread utilization
   - Ensure FFmpeg uses all cores (`-threads 0`)
   - Set process priority to HIGH_PRIORITY_CLASS
   - Thread affinity assignment

3. ✅ Detect and use best available GPU
   - Check for CUDA capability
   - Fall back to Quick Sync, AMD, then CPU

### Phase 2: Important (Medium Impact, Medium Effort)
4. ✅ RAM optimization
   - Implement memory-mapped files
   - Add buffer pool pre-allocation
   - Streaming processing mode

5. ✅ Advanced FFmpeg settings
   - Look-ahead disable for speed
   - Async depth tuning
   - Frame-level parallelization

### Phase 3: Enhancement (Good Impact, High Effort)
6. GPU-CPU parallel processing
   - Concurrent encode/decode
   - Pipeline architecture
   - Resource balancing

7. Batch processing improvements
   - Queue multiple exports
   - Smart resource distribution
   - Parallel task execution

### Phase 4: Polish (Nice to Have)
8. Performance monitoring
   - Real-time CPU/GPU/RAM usage display
   - Performance profiling
   - Optimization suggestions

---

## Expected Performance Improvements

### Baseline (Current)
- H.264 encoding: ~100-200 FPS (depends on GPU)
- CPU encoding: ~20-40 FPS
- Average video generation: 2-5 minutes (5 min video)

### After Phase 1-2 Optimizations
- H.264 encoding: ~200-400 FPS (2-4x faster)
- CPU encoding: ~40-80 FPS (2-4x faster)
- Average video generation: 1-2 minutes (50% faster)
- RAM usage: Same or slightly less

### After Full Implementation
- Parallel processing: Multiple exports simultaneously
- 4-6x overall improvement for single task
- 2-3x per-task when doing batch operations
- Full resource utilization (CPU, GPU, RAM)

---

## Configuration File Changes

### Add to Settings
```json
{
  "performanceProfile": "fast",  // ultra_speed, fast, balanced, quality
  "cpuMaxThreads": -1,           // -1 = auto-detect (use all)
  "gpuPreferred": true,
  "enableGpuMemoryOptimization": true,
  "allowParallelExports": true,
  "maxParallelExports": 2,       // 0 = unlimited (resource-based)
  "useMemoryMapping": true,
  "bufferPoolSize": "256MB",
  "processThreadPriority": "HIGH_PRIORITY_CLASS"
}
```

---

## Code Changes Required

### 1. FFmpeg Command Generation
- Add performance profile enum
- Build encoder options based on profile
- Add adaptive quality parameters

### 2. Process Management
- SetPriorityClass() on worker processes
- SetThreadPriority() on worker threads
- GetProcessAffinityMask() and SetThreadAffinityMask()

### 3. Resource Detection
- EnumSystemGpus() - Detect NVIDIA/AMD/Intel GPUs
- GetSystemInfo() - Get CPU core count
- GlobalMemoryStatusEx() - Get total RAM

### 4. Settings Storage
- Add performance profile selection to UI
- Save/load from registry or config file
- Provide preset options

---

## Notes & Considerations

**Hardware Variability**:
- Settings must adapt to system hardware
- Low-end systems: conservative defaults
- High-end systems: aggressive optimization
- Mixed systems: hybrid approach

**Quality vs Speed Trade-off**:
- Lower CRF/quality value = better quality but slower
- Higher preset number = faster but less flexible
- Provide user control via profiles

**Driver Requirements**:
- Quick Sync: Intel Graphics drivers updated
- CUDA: NVIDIA drivers + CUDA toolkit
- AMD: Latest AMDGPU drivers
- Fallback always available (CPU)

**Stability**:
- Keep CPU fallback as reliable option
- Test all hardware combinations
- Error handling for GPU failures

---

## Success Metrics

After implementation, measure:
- Video export time (target: < 50% of original)
- CPU utilization (target: 80-95% average)
- GPU utilization (target: 90-99% when available)
- RAM usage (target: same or less than current)
- Quality: No visual degradation in output

---

**Status**: 🔵 Ready for Implementation (Phase 1)
**Estimated Effort**: 
- Phase 1-2: 4-6 hours
- Phase 3-4: 6-10 hours
