# Quick Start Testing Guide

**Purpose**: Get up and running with the new performance features immediately
**Duration**: 10-15 minutes
**Prerequisites**: Build the project, Basic understanding of render profiles

---

## 1. Build & Launch (2 minutes)

### Step 1: Rebuild the Solution
```
Visual Studio → Build → Rebuild Solution
Expected Result: 0 errors, 0 warnings
```

### Step 2: Launch Audio Make
```
Debug → Start Debugging (or press F5)
Expected Result: Application starts normally
```

---

## 2. Verify Phase 1 Initialization (3 minutes)

### Step 1: Check Hardware Detection

Add a breakpoint in InitializePerformanceSettings() (line 1448)

```cpp
// Around line 1448
void InitializePerformanceSettings()
{
	if (g_performanceSettings.autoDetectHardware)
	{
		// BREAKPOINT HERE
		int cpuCores = GetAvailableCpuCores();
		g_performanceSettings.enableGpuAcceleration = HasQuickSyncGpu();

		// Check these values:
		// - cpuCores should be >= 1
		// - enableGpuAcceleration depends on Intel processor
	}
}
```

### Step 2: Verify Performance Settings

After initialization, check these values:
```
g_performanceSettings.renderProfile
  - Should be: UltraSpeed (8+ cores), Fast (4-7), Balanced (1-3)

g_performanceSettings.enableGpuAcceleration
  - Should be: true (Intel), false (AMD/other)

g_performanceSettings.cpuMaxThreads
  - Should be: Your actual CPU core count
```

### Step 3: Test GetOptimalEncoderOptions()

Add a debug breakpoint and check:
```cpp
// Test GPU options
std::wstring gpuFast = GetOptimalEncoderOptions(true, RenderProfile::Fast);
// Should return: L"-c:v h264_qsv -preset 6 -global_quality 20"

// Test CPU options
std::wstring cpuFast = GetOptimalEncoderOptions(false, RenderProfile::Fast);
// Should return: L"-c:v libx264 -preset fast -crf 18 -threads 0"
```

---

## 3. Test Profile Generation (3 minutes)

### Test All 4 Render Profiles

Create a simple test to verify all profiles generate correct options:

```cpp
// Test GPU encoder for all profiles
struct TestCase {
	RenderProfile profile;
	const wchar_t* expectedContains;
};

TestCase gpuTests[] = {
	{ RenderProfile::UltraSpeed, L"preset 7" },
	{ RenderProfile::Fast, L"preset 6" },
	{ RenderProfile::Balanced, L"preset 5" },
	{ RenderProfile::Quality, L"preset 1" }
};

for (const auto& test : gpuTests) {
	std::wstring options = GetOptimalEncoderOptions(true, test.profile);
	assert(options.find(test.expectedContains) != std::wstring::npos);
	printf("✓ GPU %d: %ls\n", (int)test.profile, options.c_str());
}

// Test CPU encoder for all profiles
TestCase cpuTests[] = {
	{ RenderProfile::UltraSpeed, L"ultrafast" },
	{ RenderProfile::Fast, L"fast" },
	{ RenderProfile::Balanced, L"medium" },
	{ RenderProfile::Quality, L"slow" }
};

for (const auto& test : cpuTests) {
	std::wstring options = GetOptimalEncoderOptions(false, test.profile);
	assert(options.find(test.expectedContains) != std::wstring::npos);
	printf("✓ CPU %d: %ls\n", (int)test.profile, options.c_str());
}
```

**Expected Output**:
```
✓ GPU 0: -c:v h264_qsv -preset 7 -global_quality 23 -look_ahead 0 -async_depth 1
✓ GPU 1: -c:v h264_qsv -preset 6 -global_quality 20
✓ GPU 2: -c:v h264_qsv -preset 5 -global_quality 18
✓ GPU 3: -c:v h264_qsv -preset 1 -global_quality 15
✓ CPU 0: -c:v libx264 -preset ultrafast -crf 20 -threads 0
✓ CPU 1: -c:v libx264 -preset fast -crf 18 -threads 0
✓ CPU 2: -c:v libx264 -preset medium -crf 18 -threads 0
✓ CPU 3: -c:v libx264 -preset slow -crf 15 -threads 0
```

---

## 4. Test Export with Different Profiles (5-10 minutes)

### Export Test 1: Balanced Profile (Original)

1. Set profile manually:
```cpp
g_performanceSettings.renderProfile = RenderProfile::Balanced;
```

2. Create a small test video (1-2 minutes)
3. Export to MP4
4. **Record Time**: Note the export duration

### Export Test 2: Fast Profile

1. Set profile:
```cpp
g_performanceSettings.renderProfile = RenderProfile::Fast;
```

2. Export the same video
3. **Record Time**: Note the duration

### Export Test 3: UltraSpeed Profile

1. Set profile:
```cpp
g_performanceSettings.renderProfile = RenderProfile::UltraSpeed;
```

2. Export the same video
3. **Record Time**: Note the duration

### Compare Results

```
Export Duration Comparison:
Balanced:   X seconds (baseline - 100%)
Fast:       Y seconds (should be ~25-35% faster)
UltraSpeed: Z seconds (should be ~40-80% faster)

Speed Improvement:
Fast:       (X - Y) / X * 100 = ____%
UltraSpeed: (X - Z) / X * 100 = ____%
```

**Expected Results**:
- Fast should be 25-35% faster than Balanced
- UltraSpeed should be 40-80% faster than Balanced
- Video quality should remain acceptable (especially with Fast profile)

---

## 5. Quality Verification (5 minutes)

### Check Output Quality

For each exported video:

1. **Visual Inspection**
   - Open in media player
   - Look for artifacts, blocky sections, color banding
   - Compare Fast vs Quality profiles side-by-side

2. **Bitrate Comparison**
   ```
   Balanced:   18 CRF, 5-10 Mbps (high quality)
   Fast:       18 CRF, 5-10 Mbps (same quality, faster CPU usage)
   UltraSpeed: 20 CRF, 3-5 Mbps (lower quality, much faster)
   ```

3. **File Size Comparison**
   ```
   Get file sizes:
   Balanced video: ___ MB
   Fast video:     ___ MB (should be similar)
   UltraSpeed:     ___ MB (should be ~50-70% of Balanced)
   ```

---

## 6. Test Phase 2A Infrastructure (Optional, Advanced)

### Add Debug Output to Queue Functions

Add logging to verify parallel queue functionality:

```cpp
void EnqueueEncodingTask(const EncodingTask& task)
{
	printf("DEBUG: Enqueueing task %ls (type: %d, priority: %d)\n",
		   task.taskId.c_str(), (int)task.type, task.priority);

	// ... existing code ...
}

bool GetNextEncodingTask(EncodingTask& outTask)
{
	bool found = /* existing logic */;
	if (found) {
		printf("DEBUG: Got task %ls from queue\n", outTask.taskId.c_str());
	}
	return found;
}

void CompleteEncodingTask(const std::wstring& taskId, HRESULT result)
{
	printf("DEBUG: Task %ls completed with result 0x%08X\n", 
		   taskId.c_str(), result);
	// ... existing code ...
}
```

### Monitor Queue Operations

1. Set breakpoints in queue functions
2. Trigger an export operation
3. Watch the debug output
4. Verify queue operates correctly (even though workers are placeholder)

---

## 7. Troubleshooting

### Issue: Performance not improving
**Solution**:
- Verify g_performanceSettings.renderProfile is set correctly
- Check that encoder options are being used (add log statements)
- Ensure FFmpeg binary is up-to-date

### Issue: GPU detection returning false on Intel system
**Solution**:
- Update Intel graphics drivers
- Check Windows Device Manager for Intel graphics
- Some systems may not have Quick Sync (older processors)

### Issue: Crashes during export
**Solution**:
- Ensure test video is small (< 5 minutes)
- Check FFmpeg installation
- Verify codec support on your system

### Issue: Profile seems to have no effect
**Solution**:
- Verify g_performanceSettings initialized at startup
- Add printf statements to GetOptimalEncoderOptions()
- Confirm FFmpeg encoder calls are using new options

---

## 8. Data to Collect

Document these findings for future reference:

```
System Information:
CPU: _____ (cores: _____)
GPU: _____ (Intel Quick Sync: Yes/No)
OS: Windows _____ (version)
FFmpeg: _____ (version)

Export Test Results:
Test File: 2-minute video, resolution: ____
Codec: H.264

Balanced Profile:
  Duration: _____ seconds
  File size: _____ MB
  Quality: Good/Acceptable/Poor

Fast Profile:
  Duration: _____ seconds
  Improvement: _____ % faster
  File size: _____ MB
  Quality: Good/Acceptable/Poor

UltraSpeed Profile:
  Duration: _____ seconds
  Improvement: _____ % faster
  File size: _____ MB
  Quality: Good/Acceptable/Poor

GPU Acceleration:
  Detected: Yes/No
  Used for encoding: Yes/No
  Performance with GPU: _____ % faster than CPU

Notes:
_________________________________
_________________________________
```

---

## 9. Next Steps After Testing

### If Performance Improvement Confirmed
1. Document exact measurements
2. Plan Phase 2A integration with video/audio generation
3. Create performance benchmarking suite
4. Consider Phase 2B-2F implementations

### If Performance Issues Found
1. Check PERFORMANCE_QUICK_REFERENCE.md troubleshooting section
2. Review encoder settings in GetOptimalEncoderOptions()
3. Verify FFmpeg command-line parameters
4. Check hardware capabilities

### For Phase 2A Testing
1. Wait for Phase 2A integration with actual video/audio generation
2. Test parallel encoding when workers are connected
3. Measure 33% improvement (10s vs 15s for video+audio)
4. Compare GPU utilization (sequential vs parallel)

---

## 10. Document Issues Found

### Template for Bug Reports

```
Issue: [Description]
Steps to Reproduce:
  1. [Step 1]
  2. [Step 2]
  3. [Step 3]
Expected Result: [What should happen]
Actual Result: [What actually happened]
System: [CPU cores, GPU, OS]
Attachments: [Screenshots, logs]
```

---

## Success Criteria

✅ Application builds and runs without errors
✅ Performance settings initialize at startup
✅ Hardware detection completes successfully
✅ All 4 render profiles generate correct FFmpeg options
✅ Fast profile exports 25-35% faster than Balanced
✅ UltraSpeed profile exports 40-80% faster than Balanced
✅ Video quality acceptable for chosen profile
✅ No crashes during export operations
✅ GPU acceleration detected correctly

---

## Quick Reference Commands

### View Performance Settings
```cpp
printf("Current Profile: %d\n", (int)g_performanceSettings.renderProfile);
printf("GPU Acceleration: %s\n", g_performanceSettings.enableGpuAcceleration ? "Yes" : "No");
printf("CPU Cores: %d\n", g_performanceSettings.cpuMaxThreads);
```

### Force Specific Profile
```cpp
g_performanceSettings.renderProfile = RenderProfile::Fast;  // 1 = Fast
// or
g_performanceSettings.renderProfile = RenderProfile::UltraSpeed;  // 0 = UltraSpeed
```

### Disable GPU Acceleration
```cpp
g_performanceSettings.enableGpuAcceleration = false;
// Will force CPU encoding even on Intel systems
```

---

## Support Resources

- **User Guide**: PERFORMANCE_QUICK_REFERENCE.md
- **Technical Details**: PHASE1_IMPLEMENTATION_COMPLETE.md
- **Troubleshooting**: PERFORMANCE_QUICK_REFERENCE.md (Common Issues section)
- **Full Architecture**: PHASE2_IMPLEMENTATION_PLAN.md

---

**Testing Duration**: 10-15 minutes
**Difficulty Level**: Beginner to Intermediate
**Required Skills**: Basic debugging, understanding of rendering profiles

Good luck with testing! 🚀

