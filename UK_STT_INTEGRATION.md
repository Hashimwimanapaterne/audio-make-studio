# UK STT Model Integration - Summary of Changes

## Overview
Added UK English speech models as additional options alongside existing US-based models in the Audio Make application.

## Changes Made

### 1. C++ Frontend (TextToSpeech.cpp)

#### Voice Selection Infrastructure
- Added `SelectedKokoroIsUK()` function to detect when UK voices are selected
- Added `SelectedKokoroLanguageCode()` function to return "en-gb" for UK voices or "en-us" for US voices
- Added `LanguageCodeFromVoiceId()` helper function to determine language code from voice ID prefix
- Updated `SelectedKokoroVoiceIndex()` to handle the new expanded combo box indices
- Updated `SelectedKokoroUsesOpenVino()` to work with new index ranges
- Updated `SelectedKokoroOpenVinoModel()` to correctly identify model versions
- Updated `SelectedKokoroVoice()` to return UK voice IDs (gb_james, gb_madison, gb_alice, gb_charlie) when UK selection is active
- Updated `PodcastVoiceId()` to support both US and UK voice selections for podcasts

#### UI Changes
- Updated combo box initialization to add UK English voice options:
  - Kokoro (DirectML GPU UK) - James, Madison, Alice, Charlie
  - Kokoro (OpenVINO INT8 GPU UK) - James, Madison, Alice, Charlie
  - Kokoro (OpenVINO FP16 GPU UK) - James, Madison, Alice, Charlie
- Renamed existing US voices to include "US" label for clarity
- Updated KinyarwandaEngineSelection constant from 13 to 25 to accommodate new options

#### Task Structures
- Added `std::wstring kokoroLanguageCode;` field to `VideoGenerationTask`
- Added `std::wstring kokoroLanguageCode;` field to `AudioGenerationTask`

#### RunKokoro Function
- Added `const std::wstring& langCode = L"en-us"` parameter to RunKokoro function signature
- Updated command line construction to pass `--lang` parameter to Python worker
- Updated all RunKokoro call sites to pass the appropriate language code

#### Call Site Updates
- Preview voice generation (line 4158): Uses SelectedKokoroLanguageCode()
- Video generation (line 5651): Uses task->kokoroLanguageCode
- Podcast speech generation (line 6586): Uses LanguageCodeFromVoiceId() to determine language from voice ID
- Audio generation (line 6866): Uses task->kokoroLanguageCode
- Fallback GPU to CPU (line 6476): Passes langCode through

### 2. Python Worker (KokoroWorker.py)

#### Argument Parsing
- Added `--lang` argument with default value "en-us"
- Argument position: after `--speed`, before other boolean flags

#### Language Code Usage
- Updated `run_openvino()` function:
  - Changed `lang_code="a"` to `lang_code=args.lang` in preprocess_input call
- Updated `run_onnx()` function:
  - Changed hardcoded "en-us" to `args.lang` in engine._prepare() call (line 110)
  - Changed hardcoded "en-us" to `args.lang` in engine.create_stream() call (line 121)

## Voice Mapping

### US Voices (en-us)
- af_sarah (American Female Sarah)
- af_bella (American Female Bella)
- af_nicole (American Female Nicole)
- am_michael (American Male Michael)

### UK Voices (en-gb)
- gb_james (Great British James)
- gb_madison (Great British Madison)
- gb_alice (Great British Alice)
- gb_charlie (Great British Charlie)

## Combo Box Index Layout (New)
```
0:  Piper
1-4:   Kokoro (DirectML GPU US) - Sarah, Bella, Nicole, Michael
5-8:   Kokoro (DirectML GPU UK) - James, Madison, Alice, Charlie
9-12:  Kokoro (OpenVINO INT8 GPU US) - Sarah, Bella, Nicole, Michael
13-16: Kokoro (OpenVINO INT8 GPU UK) - James, Madison, Alice, Charlie
17-20: Kokoro (OpenVINO FP16 GPU US) - Sarah, Bella, Nicole, Michael
21-24: Kokoro (OpenVINO FP16 GPU UK) - James, Madison, Alice, Charlie
25:    Kinyarwanda MMS (CPU; non-commercial)
```

## Implementation Notes

1. **Voice Naming Convention**: UK voices use "gb_" prefix to distinguish from US voices "af_"/"am_"
2. **Language Code Format**: 
   - US: "en-us" (lowercase)
   - UK: "en-gb" (lowercase)
3. **Backward Compatibility**: Default language code is "en-us" in Python worker, maintaining existing behavior
4. **No Model Changes Required**: The underlying Kokoro model and OpenVINO packages support UK English voices natively through the existing voice bins and models
5. **Accent Parameter**: For OpenVINO, the lang_code parameter has been updated to use full language codes instead of single-letter codes

## Testing Recommendations

1. Test voice preview with both US and UK voices
2. Test video generation with UK narration voices
3. Test podcast mode with mixed US/UK speakers
4. Test audio-only generation with UK voices
5. Verify GPU to CPU fallback with UK voices
6. Confirm OpenVINO INT8 and FP16 models work with UK voices
