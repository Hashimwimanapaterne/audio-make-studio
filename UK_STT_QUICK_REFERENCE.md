# UK STT Model Integration - Quick Reference

## Changes at a Glance

### What Changed?
Added UK English voice options alongside existing US English voices for Kokoro speech synthesis.

### Where Did It Change?

#### C++ (TextToSpeech.cpp)
- **Voice Selection Logic**: Added language code detection
- **UI Combo Boxes**: 14 options → 26 options (12 new UK voices)
- **RunKokoro Function**: Added `langCode` parameter
- **Task Structures**: Added `kokoroLanguageCode` field

#### Python (KokoroWorker.py)
- **Command Line Arguments**: Added `--lang` parameter
- **Speech Synthesis**: Updated Kokoro engine calls to use language code

### Voice IDs

```
US: af_sarah, af_bella, af_nicole, am_michael → "en-us"
UK: gb_james, gb_madison, gb_alice, gb_charlie → "en-gb"
```

### UI Changes

**Main Engine Combo Box**: 26 options
```
0:  Piper
1-4:   Kokoro (DirectML GPU US)
5-8:   Kokoro (DirectML GPU UK)       ← NEW
9-12:  Kokoro (OpenVINO INT8 GPU US)
13-16: Kokoro (OpenVINO INT8 GPU UK)  ← NEW
17-20: Kokoro (OpenVINO FP16 GPU US)
21-24: Kokoro (OpenVINO FP16 GPU UK)  ← NEW
25: Kinyarwanda MMS
```

**Podcast Voice Combos**: 8 options (4 US + 4 UK)

### Code Examples

#### Using UK Voice for Audio Generation
```cpp
// Voice selection automatically returns UK voice ID
const wchar_t* voiceId = SelectedKokoroVoice();  // "gb_james"
const wchar_t* langCode = SelectedKokoroLanguageCode();  // "en-gb"

RunKokoro(owner, text, outputPath, voiceId, rate, 
		  failedStep, errorDetail, false, useOpenVino, 
		  openVinoModel, false, L"af_sarah", L"am_michael", langCode);
```

#### Python Worker Processing
```python
# Command line received from C++ application:
# python.exe KokoroWorker.py ... --voice gb_james --lang en-gb ...

# In Python:
args.voice = "gb_james"
args.lang = "en-gb"

# Passed to Kokoro engine:
engine._prepare(..., lang="en-gb")
engine.create_stream(..., lang="en-gb")
```

#### Podcast Mode (Mixed Accents)
```cpp
// Host voice: UK (index 4 in podcast voices)
const wchar_t* hostVoiceId = PodcastVoiceId(4);  // "gb_james"
const wchar_t* hostLangCode = LanguageCodeFromVoiceId(hostVoiceId);  // "en-gb"

// Guest voice: US (index 0)
const wchar_t* guestVoiceId = PodcastVoiceId(0);  // "af_sarah"
const wchar_t* guestLangCode = LanguageCodeFromVoiceId(guestVoiceId);  // "en-us"

// Each generates with correct accent
RunKokoro(..., hostVoiceId, ..., hostLangCode);  // British accent
RunKokoro(..., guestVoiceId, ..., guestLangCode);  // American accent
```

## Testing Quick Start

### Manual Testing Steps

1. **Voice Preview**
   - Select Kokoro (DirectML GPU UK) - James
   - Click "Try the Selected Voice"
   - Listen: Should hear British accent

2. **Audio Generation**
   - Select Kokoro (DirectML GPU UK) - Madison
   - Enter text in audio generation section
   - Generate audio
   - Verify: Output has British English pronunciation

3. **Podcast Mode**
   - Set Host: Sarah (US)
   - Set Guest: James (UK)
   - Create podcast with both speakers
   - Verify: Different accents for each speaker

4. **GPU Fallback**
   - Select OpenVINO UK voice
   - Trigger GPU error (if testing CPU fallback)
   - Verify: Falls back to CPU with correct language

## Integration Points

### Call Chain for UK Voice Generation

```
User Selects Voice in UI
		↓
SelectedKokoroVoice() → "gb_james"
SelectedKokoroLanguageCode() → "en-gb"
		↓
GenerateAudio() / GenerateVideo() / GeneratePodcast()
		↓
RunKokoro(..., voice="gb_james", langCode="en-gb")
		↓
Builds command line:
  python.exe KokoroWorker.py ... --voice gb_james --lang en-gb
		↓
Python Worker
		↓
engine._prepare(..., lang="en-gb")
engine.create_stream(..., lang="en-gb")
		↓
Kokoro Model generates UK English speech
		↓
24kHz PCM WAV output with British accent
```

## Backward Compatibility Notes

✅ **Fully Compatible**
- Old saved projects: Load with US voices (default)
- Python worker: Works without `--lang` (defaults to "en-us")
- Existing code: No breaking changes

## Extension Guide

### To Add Australian English Support

1. Update combo box initialization:
   ```cpp
   // Add after UK voices
   SendMessageW(g_speechEngineCombo, CB_ADDSTRING, 0, 
				reinterpret_cast<LPARAM>(L"Kokoro (DirectML GPU AU) - Alex"));
   ```

2. Update voice arrays:
   ```cpp
   static const wchar_t* auVoices[] = { L"au_alex", ... };
   ```

3. Update language detection:
   ```cpp
   const wchar_t* LanguageCodeFromVoiceId(const wchar_t* voiceId) {
	   if (voiceId[0] == L'a' && voiceId[1] == L'u') return L"en-au";
	   if (voiceId[0] == L'g' && voiceId[1] == L'b') return L"en-gb";
	   return L"en-us";
   }
   ```

4. Update combo box selection logic as needed

## Performance Notes

- Language code selection: **Negligible** (O(1))
- Python argument parsing: **Negligible** (single string parse)
- Speech generation: **Same speed** as before
- No additional memory usage

## Debugging

### If UK voice generation fails:

1. **Check voice ID**: Should start with "gb_"
   ```cpp
   const wchar_t* voice = SelectedKokoroVoice();
   // Expected for UK: gb_james, gb_madison, gb_alice, gb_charlie
   ```

2. **Check language code**: Should be "en-gb"
   ```cpp
   const wchar_t* lang = SelectedKokoroLanguageCode();
   // Expected: L"en-gb" or L"en-us"
   ```

3. **Check command line**: Should include `--lang en-gb`
   ```cpp
   // Add debug output in RunKokoro before CreateProcessW
   OutputDebugStringW(commandLine.c_str());
   ```

4. **Check Python output**: Monitor stderr for errors
   ```
   Kokoro error: [language-specific error message]
   ```

## Common Questions

**Q: Where are the UK voice files?**
A: Same location as US voices (voices-v1.0.bin). Kokoro model contains both.

**Q: Do I need to download anything new?**
A: No, existing Kokoro installation includes UK voices.

**Q: Can I mix US and UK in podcast?**
A: Yes! Set host to US voice, guest to UK voice.

**Q: What about other languages?**
A: This implementation supports only English variants. For new languages, extend the language code detection logic.

**Q: Is there a performance difference?**
A: No, UK voices run at same speed as US voices.

## Support Resources

- **Implementation Details**: See UK_STT_ARCHITECTURE.md
- **Testing Guide**: See UK_STT_TESTING.md
- **Integration Reference**: See UK_STT_INTEGRATION.md
- **Full Summary**: See UK_STT_COMPLETION_SUMMARY.md
