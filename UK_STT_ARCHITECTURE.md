# UK STT Model Integration - Technical Architecture

## Overview
This document describes the technical architecture of UK English speech synthesis model support added to the Audio Make application.

## System Architecture

```
┌─────────────────────────────────────────────────────────────────┐
│                        Audio Make UI (C++)                      │
│                    (TextToSpeech.cpp Main)                      │
├─────────────────────────────────────────────────────────────────┤
│                    Voice Selection Logic                         │
│  ┌────────────────────────────────────────────────────────────┐ │
│  │ SelectedKokoroVoice()      → Returns voice ID (US or UK)   │ │
│  │ SelectedKokoroLanguageCode() → Returns "en-us" or "en-gb"  │ │
│  │ SelectedKokoroIsUK()       → Boolean check                 │ │
│  │ LanguageCodeFromVoiceId()  → Derives lang from prefix      │ │
│  │ PodcastVoiceId()           → Maps index to voice ID        │ │
│  └────────────────────────────────────────────────────────────┘ │
├─────────────────────────────────────────────────────────────────┤
│                       RunKokoro Function                         │
│  ┌────────────────────────────────────────────────────────────┐ │
│  │ Parameters:                                                 │ │
│  │  - text: Input speech text                                 │ │
│  │  - voice: Voice ID (af_sarah, gb_james, etc.)            │ │
│  │  - langCode: Language code (en-us, en-gb)   ← NEW         │ │
│  │  - useOpenVino: Boolean for backend selection             │ │
│  │  - podcastMode: Boolean for podcast processing            │ │
│  └────────────────────────────────────────────────────────────┘ │
│                                                                   │
│          Constructs command line with --lang parameter ← NEW    │
└─────────────────────────────────────────────────────────────────┘
							  │
							  ▼
		┌────────────────────────────────────────┐
		│   Python Subprocess (KokoroWorker.py)  │
		│                                        │
		│  Arguments:                            │
		│  --model (path)                        │
		│  --voice (ID)                          │
		│  --lang (en-us or en-gb)  ← NEW       │
		│  --speed (float)                       │
		│  --output (path)                       │
		│  [--cpu, --openvino, --podcast]        │
		└────────────────────────────────────────┘
							  │
							  ▼
		┌────────────────────────────────────────┐
		│      Kokoro Speech Synthesis            │
		├────────────────────────────────────────┤
		│  ONNX Runtime (DirectML Backend):      │
		│  - engine._prepare(..., lang=args.lang)│
		│  - engine.create_stream(..., lang=...) │
		│                                        │
		│  OpenVINO GPU Backend:                 │
		│  - preprocess_input(..., lang_code=...) │
		└────────────────────────────────────────┘
							  │
							  ▼
		┌────────────────────────────────────────┐
		│        24kHz PCM WAV Output             │
		│  (US or UK English pronunciation)      │
		└────────────────────────────────────────┘
```

## Component Details

### 1. Voice Selection System

#### Voice ID Mapping
```
Combo Box Index → Voice ID → Language Code
─────────────────────────────────────────
0:              [Piper]            [varies]
1-4:            af_sarah...michael → en-us
5-8:   NEW      gb_james...charlie → en-gb
9-12:           af_sarah...michael → en-us
13-16: NEW      gb_james...charlie → en-gb
17-20:          af_sarah...michael → en-us
21-24: NEW      gb_james...charlie → en-gb
25:             [Kinyarwanda]      [varies]
```

#### Voice ID Prefix Convention
- `af_` = American Female (US English)
- `am_` = American Male (US English)
- `gb_` = Great British (UK English)
- Prefixes are used for language code detection in `LanguageCodeFromVoiceId()`

### 2. Language Code Parameter Flow

#### C++ to Python
1. User selects voice in combo box
2. `SelectedKokoroVoice()` returns voice ID
3. `SelectedKokoroLanguageCode()` returns language code
4. `RunKokoro()` receives both parameters
5. Command line constructed with `--lang <code>` argument
6. Python subprocess receives argument

#### Python Processing
1. `argparse` parses `--lang` argument
2. Default value "en-us" for backward compatibility
3. Language code passed to Kokoro engine methods:
   - `engine._prepare(..., lang=args.lang)` for ONNX
   - `model.preprocess_input(..., lang_code=args.lang)` for OpenVINO

### 3. Task Structure Integration

#### VideoGenerationTask & AudioGenerationTask
```cpp
struct AudioGenerationTask {
	std::wstring kokoroVoice;        // Voice ID (af_sarah, gb_james)
	std::wstring kokoroLanguageCode; // Language code (en-us, en-gb) ← NEW
	// ... other fields
};
```

Initialization:
```cpp
task->kokoroVoice = SelectedKokoroVoice();
task->kokoroLanguageCode = SelectedKokoroLanguageCode();
```

Usage:
```cpp
RunKokoro(..., task->kokoroVoice, ..., task->kokoroLanguageCode);
```

### 4. Podcast Mode Enhancements

For podcast mode, language code is derived from voice ID:
```cpp
const wchar_t* voiceId = PodcastVoiceId(voice);
const wchar_t* langCode = LanguageCodeFromVoiceId(voiceId);
result = RunKokoro(..., voiceId, ..., langCode);
```

This allows mixing US and UK voices in the same podcast.

## Data Flow for UK English Generation

### Scenario: Generate Speech with UK Voice

```
User Selection:
  Engine: Kokoro (DirectML GPU UK)
  Voice: James

↓
Backend Processing:

  SelectedKokoroVoice() 
	→ Voice Index 5 (DirectML UK, James)
	→ Returns: "gb_james"

  SelectedKokoroLanguageCode()
	→ Checks SelectedKokoroIsUK()
	→ Index 5 is in range [5,8]
	→ Returns: "en-gb"

  RunKokoro() Called:
	Parameters:
	- voice = "gb_james"
	- langCode = "en-gb"
	- useOpenVino = false
	- podcastMode = false

  Command Line:
	python.exe KokoroWorker.py 
	  --model kokoro-v1.0.fp16.onnx
	  --voices voices-v1.0.bin
	  --voice gb_james
	  --lang en-gb
	  --speed 1.0

↓
Python Worker:

  args.voice = "gb_james"
  args.lang = "en-gb"

  engine._prepare(..., lang="en-gb")
  engine.create_stream(..., lang="en-gb")

  Kokoro Model:
	Voice embedding: gb_james
	Language config: en-gb
	Phoneme set: British English phonemes
	Prosody: British English intonation

↓
Output:
  24kHz PCM WAV with British English pronunciation
```

## Backward Compatibility

### Default Behavior
- When `--lang` not provided, Python worker defaults to "en-us"
- Existing command invocations without `--lang` still work
- US voices selected by default in UI

### Saved Projects
- Projects saved before UK support: load with US voices
- Language code derived from voice ID on load
- No data corruption or loss

## Extension Points

### Adding New Language Variants
To add support for another English variant (e.g., Australian):
1. Add voice ID with new prefix (e.g., `au_` for Australian)
2. Update combo box to include new options
3. Update `SelectedKokoroIsUK()` to include new range checks (or generalize)
4. Update `LanguageCodeFromVoiceId()` to map new prefix to language code
5. Ensure Kokoro voice bin contains the new voice embeddings

### Supporting Other Languages
To support non-English languages:
1. Create language detection function from voice ID prefix
2. Add language code mapping for new languages
3. Update Kokoro worker to validate language support
4. Ensure underlying Kokoro model supports language

## Performance Characteristics

### Language Code Resolution
- `SelectedKokoroLanguageCode()`: O(1) - simple selection check
- `LanguageCodeFromVoiceId()`: O(1) - prefix check
- No performance impact on speech generation

### Model Selection
- Language code doesn't change model loading
- Same Kokoro model for US and UK
- Language parameter interpreted by model at runtime

### Speech Generation
- UK voice generation: Same speed as US voices
- DirectML: GPU acceleration available for UK
- OpenVINO: GPU acceleration available for UK (Intel GPU)

## Testing Considerations

### Unit Level
- Test voice ID to language code mapping
- Test index ranges for voice selection
- Test command line argument construction

### Integration Level
- Test Python subprocess receives correct language code
- Test Kokoro model processes language code parameter
- Test audio output has correct accent/pronunciation

### System Level
- Test full workflow from UI selection to audio generation
- Test podcast mode with mixed accents
- Test project save/load with UK voices
- Test GPU to CPU fallback with UK voices

## Future Enhancements

1. **Language-Specific UI Labels**: Show phonetic guides for different accents
2. **Accent Selection**: Allow fine-tuning of accent variants within language
3. **Language Auto-Detection**: Automatically select language based on input text
4. **Voice Analysis**: Preview differences between US and UK pronunciation
5. **Custom Language Packs**: Support user-provided language configurations
