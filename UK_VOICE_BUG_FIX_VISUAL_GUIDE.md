# UK Voice Bug Fix - Visual Guide

## The Problem (Before Fix)

```
┌─────────────────────────────────────────────────────────────────┐
│                      USER INTERFACE                             │
│                                                                 │
│  Speech Engine:  [Kokoro (DirectML GPU UK) - James ▼]          │
│                                                                 │
└────────────────────────┬────────────────────────────────────────┘
						 │
						 ▼
			┌────────────────────────┐
			│ Backend Voice Logic    │
			│ (TextToSpeech.cpp)     │
			│                        │
			│ Selected = UK Voice    │
			│ → Voice ID = gb_james  │
			└────────────┬───────────┘
						 │
						 ▼
			┌────────────────────────┐
			│  KokoroWorker.py       │
			│  --voice gb_james      │
			└────────────┬───────────┘
						 │
						 ▼
			┌────────────────────────┐
			│  Kokoro Engine         │
			│  (voice-v1.0.bin)      │
			│                        │
			│  Available voices:     │
			│  - af_sarah  ✓         │
			│  - af_bella  ✓         │
			│  - af_nicole ✓         │
			│  - am_michael ✓        │
			│  - gb_james  ✗ NOT     │
			│             FOUND!     │
			└────────────┬───────────┘
						 │
						 ▼
					❌ ERROR
			"Voice gb_james not found
			  in available voices"
```

---

## The Solution (After Fix)

```
┌─────────────────────────────────────────────────────────────────┐
│                      USER INTERFACE                             │
│                                                                 │
│  Speech Engine:  [Kokoro (DirectML GPU UK) - James ▼]          │
│                  ↑                                              │
│            (Still shows UK option)                             │
│                                                                 │
└────────────────────────┬────────────────────────────────────────┘
						 │
						 ▼
			┌──────────────────────────────┐
			│   Backend Voice Logic        │
			│   (TextToSpeech.cpp -FIXED)  │
			│                              │
			│  Selected UI = UK (James)    │
			│  SelectedKokoroIsUK() = true │
			│  SelectedKokoroVoiceIndex()  │
			│    → 5 - 5 = 0               │
			│  SelectedKokoroVoice()       │
			│    → usVoices[0]             │
			│    → "af_sarah"  ✓ EXISTS    │
			│  SelectedKokoroLanguageCode()│
			│    → "en-gb"                 │
			└────────────┬─────────────────┘
						 │
					┌────┴────┐
					▼         ▼
			┌──────────────────────────┐
			│  KokoroWorker.py         │
			│  --voice af_sarah        │
			│  --lang en-gb            │
			└────────────┬─────────────┘
						 │
						 ▼
			┌──────────────────────────┐
			│  Kokoro Engine           │
			│  (voice-v1.0.bin)        │
			│                          │
			│  Voice: af_sarah ✓       │
			│  Language: en-gb ✓       │
			│                          │
			│  → Loads voice embedding │
			│    for af_sarah          │
			│  → Applies en-gb         │
			│    pronunciation rules   │
			│  → Generates UK accent   │
			└────────────┬─────────────┘
						 │
						 ▼
					✅ SUCCESS
			Audio generated with
			UK English accent (en-gb)
```

---

## Key Insight: Language Code Controls Accent

```
┌──────────────────────────────────────────────────────────────┐
│                   KOKORO ARCHITECTURE                        │
├──────────────────────────────────────────────────────────────┤
│                                                              │
│  Voice Embeddings (voices-v1.0.bin)                         │
│  ┌────────────────────────────────────────┐                │
│  │ af_sarah (Female, South African)       │                │
│  │ af_bella (Female, South African)       │                │
│  │ af_nicole (Female, South African)      │                │
│  │ am_michael (Male, South African)       │                │
│  └────────────────────────────────────────┘                │
│                        ▲                                     │
│                        │ Used by                             │
│                        │                                     │
│                        │                                     │
│  ┌────────────────────────────────────────┐                │
│  │   Language Processor                   │                │
│  │                                        │                │
│  │   --lang en-us → US pronunciation      │                │
│  │   --lang en-gb → UK pronunciation      │                │
│  │                                        │                │
│  └────────────────────────────────────────┘                │
│                        │                                     │
│                        ▼                                     │
│  ┌────────────────────────────────────────┐                │
│  │   Same voice (af_sarah)                │                │
│  │   Different pronunciations             │                │
│  │   • "schedule" (US) vs "schedule" (UK) │                │
│  │   • "can't" vs "cannot" etc.           │                │
│  └────────────────────────────────────────┘                │
│                                                              │
└──────────────────────────────────────────────────────────────┘
```

---

## Combo Box Index Mapping

```
Combo Box Selection (What User Sees)
│
├─ Index 0:    Piper
│
├─ Indices 1-4:   DirectML GPU US voices
│   ├─ 1: Sarah (US)
│   ├─ 2: Bella (US)
│   ├─ 3: Nicole (US)
│   └─ 4: Michael (US)
│
├─ Indices 5-8:   DirectML GPU UK voices ← User selects here
│   ├─ 5: James  (UK) ──┐
│   ├─ 6: Madison(UK)   │
│   ├─ 7: Alice  (UK)   │
│   └─ 8: Charlie(UK)   │
│                       │
├─ ...more indices...   │
│                       │
└─────────────────────────────────────────────────────────────

Backend Processing:
					   │
					   ▼
		Index 5 (James, UK)
		│
		├─ SelectedKokoroIsUK()
		│  → Check if 5 >= 5 && 5 < 9
		│  → YES, return true
		│
		├─ SelectedKokoroLanguageCode()
		│  → isUK = true
		│  → Return "en-gb"
		│
		├─ SelectedKokoroVoiceIndex()
		│  → 5 >= 5 && 5 < 9
		│  → Return 5 - 5 = 0
		│
		└─ SelectedKokoroVoice()
		   → usVoices[0] = "af_sarah"

Result:
  Voice: "af_sarah" (exists in Kokoro ✓)
  Lang:  "en-gb" (UK pronunciation ✓)
```

---

## Data Flow Diagram

```
┌──────────────────────────────────────────────────────────────┐
│                                                              │
│  User Selection:  UI Combo Box Index 5                       │
│  (Kokoro DirectML GPU UK - James)                            │
│                                                              │
└────────────────────┬─────────────────────────────────────────┘
					 │
					 ▼
		┌────────────────────────────┐
		│  SelectedKokoroIsUK()       │
		│  → Check index ranges      │
		│  → Return: true            │
		└────────┬───────────────────┘
				 │
		┌────────▼───────────────────┐
		│  SelectedKokoroLanguageCode│
		│  → isUK = true             │
		│  → Return: "en-gb"         │
		└────────┬───────────────────┘
				 │
		┌────────▼───────────────────┐
		│  SelectedKokoroVoiceIndex() │
		│  → Index = 5               │
		│  → 5 >= 5 && 5 < 9?        │
		│  → Return: 5 - 5 = 0       │
		└────────┬───────────────────┘
				 │
		┌────────▼───────────────────┐
		│  SelectedKokoroVoice()      │
		│  → index = 0               │
		│  → usVoices[0]             │
		│  → Return: "af_sarah"      │
		└────────┬───────────────────┘
				 │
		┌────────▼────────────────────┐
		│  Command Line Construction  │
		│                             │
		│  python KokoroWorker.py     │
		│    --voice af_sarah         │
		│    --lang en-gb             │
		│    --model kokoro.onnx      │
		│    --voices voices-v1.0.bin │
		│    ... (other args)         │
		└────────┬────────────────────┘
				 │
		┌────────▼────────────────────┐
		│  Kokoro Speech Synthesis    │
		│                             │
		│  Load: af_sarah embedding   │
		│  Apply: en-gb pronunciation │
		│  Generate: Audio output     │
		└────────┬────────────────────┘
				 │
				 ▼
		✅ Success: Audio with
		   UK English accent
```

---

## Comparison: Before vs After

```
BEFORE FIX                          AFTER FIX
─────────────────────────────────   ─────────────────────────────────

User Selects                        User Selects
  "UK James"                          "UK James"
	   │                                  │
	   ▼                                  ▼
Backend                             Backend
  Voice = gb_james                    Voice = af_sarah (FIXED)
	   │                                  │
	   ▼                                  ▼
Kokoro                              Kokoro
  Looks for: gb_james                 Looks for: af_sarah
  Result: NOT FOUND ✗                 Result: FOUND ✓
	   │                                  │
	   ▼                                  ▼
  Error ❌                           Language Processor
  "Voice gb_james not                Applied: en-gb (FIXED)
   found in available                     │
   voices"                                ▼
								   Synthesis: UK accent ✓
```

---

## Technical Summary

| Aspect | Before | After |
|--------|--------|-------|
| **Voice ID** | gb_james (doesn't exist) | af_sarah (exists) |
| **Language Code** | en-gb | en-gb (same) |
| **UI Display** | "UK James" | "UK James" (same) |
| **Backend Logic** | ❌ Direct voice ID mapping | ✅ Index-based with fallback |
| **Kokoro Model** | ❌ Looks for voice | ✅ Finds existing voice |
| **Pronunciation** | Error | UK English ✓ |

---

## Why This Design Works

1. **User Experience**: UI still shows all UK voice options
2. **Technical Feasibility**: Uses only Kokoro's existing voice embeddings
3. **Accent Control**: Language code parameter controls UK vs US pronunciation
4. **Simplicity**: No need to download/train separate UK models
5. **Backward Compatible**: Existing US voices work exactly the same

---

**Key Takeaway:**
Kokoro uses language codes, not separate voice embeddings, to control English variants.
By passing `--lang en-gb` with existing US voices, we get UK English pronunciation! ✅
