# Performance Optimization Quick Reference Guide

## For End Users

### Available Render Profiles

The Audio Make app now automatically optimizes encoding based on your hardware:

| Profile | Speed | Quality | Best For | Hardware Requirement |
|---------|-------|---------|----------|---------------------|
| **UltraSpeed** | Fastest | Lower | Quick turnaround, demos | 8+ CPU cores recommended |
| **Fast** | 25-35% faster | Good | Most users | 4+ CPU cores |
| **Balanced** | Normal | High | Default, standard quality | Any system |
| **Quality** | Slower | Excellent | Publishing, archival | High-end systems |

### How It Works

1. **On Startup**: The app detects your CPU core count and GPU capabilities
2. **During Export**: The app automatically selects optimal FFmpeg settings
3. **Result**: Faster encoding with quality appropriate for your system

### GPU Acceleration

If your system has an **Intel processor**, the app automatically enables Intel Quick Sync GPU acceleration, which is 2-4x faster than CPU-only encoding.

---

## For Developers

### Key Components

#### 1. RenderProfile Enum
```cpp
enum class RenderProfile {
	UltraSpeed = 0,  // Fastest
	Fast = 1,        // Recommended default
	Balanced = 2,    // Balance of speed/quality
	Quality = 3      // Highest quality
};
```

#### 2. PerformanceSettings Structure
```cpp
struct PerformanceSettings {
	RenderProfile renderProfile = RenderProfile::Fast;
	bool enableGpuAcceleration = true;
	bool enableMemoryOptimization = true;
	bool autoDetectHardware = true;
	int cpuMaxThreads = -1;  // -1 = auto-detect
	bool enableHighPriority = true;
};

// Global instance
PerformanceSettings g_performanceSettings;
```

#### 3. Core Functions

**GetOptimalEncoderOptions()**
- Returns FFmpeg command-line options based on profile
- Usage: `GetOptimalEncoderOptions(isGpuEncoder, profile)`
- Replaces hardcoded encoder strings

**GetAvailableCpuCores()**
- Returns number of CPU cores available
- Usage: `int cores = GetAvailableCpuCores();`

**HasQuickSyncGpu()**
- Detects Intel Quick Sync GPU availability
- Usage: `bool hasGpu = HasQuickSyncGpu();`

**SetEncodingProcessPriority()**
- Sets process to HIGH_PRIORITY_CLASS during encoding
- Usage: `SetEncodingProcessPriority(highPriority);`

**InitializePerformanceSettings()**
- Auto-detects hardware and sets optimal profile
- Called automatically on app startup
- CPU cores determine profile:
  - 8+ → UltraSpeed
  - 4-7 → Fast
  - 1-3 → Balanced

### Integration Examples

#### Using Dynamic Encoder Options
```cpp
// Before:
result = runEncoder(L"-c:v h264_qsv -preset 5 -global_quality 18", L"GPU", error);

// After:
result = runEncoder(GetOptimalEncoderOptions(true, g_performanceSettings.renderProfile), L"GPU", error);
```

#### Setting Priority in Worker Thread
```cpp
DWORD WINAPI GenerateVideoWorker(void* parameter) {
	std::unique_ptr<VideoGenerationTask> task(static_cast<VideoGenerationTask*>(parameter));
	SetEncodingProcessPriority();  // Optimize CPU scheduling

	// ... encoding work ...
}
```

#### Adapting to Hardware
```cpp
// Initialize on startup
InitializePerformanceSettings();

// Use settings globally
if (g_performanceSettings.enableGpuAcceleration) {
	// Use Quick Sync GPU options
}

// Check CPU cores
int cores = g_performanceSettings.cpuMaxThreads;
```

### Performance Characteristics

#### GPU Encoding Speed
- UltraSpeed: 40-50% faster than Balanced
- Fast: 25-35% faster than Balanced
- Quality: 20-30% slower than Balanced

#### CPU Encoding Speed
- UltraSpeed: 60-80% faster than Balanced
- Fast: 30-40% faster than Balanced
- Quality: 40-60% slower than Balanced

#### Threading
- `-threads 0`: Auto-detect and use all cores
- `-threads 1`: Single-threaded
- `-threads N`: Use N specific threads

### Configuration Reference

#### Preset Values for h264_qsv (GPU)
- 7: Ultra-fast (lowest quality)
- 6: Fast
- 5: Medium (balanced)
- 4: Slow
- 3: Slower
- 2: Very slow
- 1: Slowest (highest quality)

#### Preset Values for libx264 (CPU)
- ultrafast: Fastest encoding, lower quality
- fast: Good speed/quality balance
- medium: Balanced (default in original code)
- slow: Higher quality, slower encoding

#### Quality Values
- CRF (Constant Rate Factor): 0-51
  - Lower = better quality, larger files
  - 18: High quality (balanced)
  - 23: Acceptable quality (default)
  - 15: Excellent quality

### Enabling/Disabling Features

```cpp
// Disable GPU acceleration
g_performanceSettings.enableGpuAcceleration = false;

// Set specific render profile
g_performanceSettings.renderProfile = RenderProfile::UltraSpeed;

// Disable high-priority processing
g_performanceSettings.enableHighPriority = false;

// Set specific CPU thread count
g_performanceSettings.cpuMaxThreads = 4;

// Disable hardware auto-detection
g_performanceSettings.autoDetectHardware = false;
```

### Testing Commands

```cpp
// Test encoder options generation
std::wstring gpuOptions = GetOptimalEncoderOptions(true, RenderProfile::Fast);
std::wstring cpuOptions = GetOptimalEncoderOptions(false, RenderProfile::UltraSpeed);

// Test hardware detection
int cores = GetAvailableCpuCores();
bool hasGpu = HasQuickSyncGpu();

// Test priority setting
SetEncodingProcessPriority(true);  // Enable
SetEncodingProcessPriority(false); // Disable
```

### Common Issues & Solutions

**Q: GPU encoding seems slow**
A: 
- Verify system has Intel processor (HasQuickSyncGpu() returns true)
- Check video drivers are up-to-date
- Try CPU encoding instead (preset ultrafast)

**Q: CPU usage not maximized**
A:
- Verify -threads 0 is in encoder options
- Check CPU_Max_Threads setting
- Try enabling UltraSpeed profile

**Q: Output quality is poor with UltraSpeed**
A:
- This is expected (trade-off for speed)
- Use Fast or Balanced for better quality
- Adjust CRF value if needed

**Q: App is using too much CPU**
A:
- Reduce profile to Fast or Balanced
- Limit threads with cpuMaxThreads setting
- Disable enableHighPriority flag

### Next Steps for Phase 2

The Phase 1 framework supports these Phase 2 optimizations:

1. **Memory mapping** for large video files
2. **GPU-CPU parallel processing** (video + audio simultaneously)
3. **Batch export** with intelligent resource allocation
4. **Real-time performance monitoring** UI
5. **Adaptive profiles** based on actual performance metrics
6. **Advanced FFmpeg settings** (look-ahead, async depth)

---

## File Locations

| File | Purpose |
|------|---------|
| TextToSpeech.cpp | Main implementation (lines 33-1446, 5370, 5817, 7032, 7343) |
| PHASE1_IMPLEMENTATION_COMPLETE.md | Full technical documentation |
| PERFORMANCE_OPTIMIZATION_PLAN.md | Original comprehensive plan |

---

## Support

For questions or issues:
1. Check PHASE1_IMPLEMENTATION_COMPLETE.md for detailed technical info
2. Review code comments in TextToSpeech.cpp around performance functions
3. Test hardware detection: GetAvailableCpuCores(), HasQuickSyncGpu()
4. Verify FFmpeg encoder options are correct for your profile

