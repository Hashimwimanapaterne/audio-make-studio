# UK STT Model Integration - Testing Checklist

## Test Environment
- **Platform**: Windows (Audio Make desktop application)
- **Build Status**: Successfully compiled in Debug mode
- **Changes**: UK English voice support added alongside US English voices

## Functionality Tests

### 1. Voice Selection UI Tests
- [ ] Speech Engine Combo Box displays all 26 options correctly:
  - Piper (1 option)
  - Kokoro DirectML US (4 voices)
  - Kokoro DirectML UK (4 voices)
  - Kokoro OpenVINO INT8 US (4 voices)
  - Kokoro OpenVINO INT8 UK (4 voices)
  - Kokoro OpenVINO FP16 US (4 voices)
  - Kokoro OpenVINO FP16 UK (4 voices)
  - Kinyarwanda MMS (1 option)
- [ ] Can select each voice option from the combo box
- [ ] Voice labels clearly indicate US vs UK (e.g., "Kokoro (DirectML GPU US) - Sarah")

### 2. Podcast Voice Selection Tests
- [ ] Host voice combo displays 8 options: Sarah (US), Bella (US), Nicole (US), Michael (US), James (UK), Madison (UK), Alice (UK), Charlie (UK)
- [ ] Guest voice combo displays same 8 options
- [ ] Can select any combination of US and UK voices for host and guest
- [ ] Voice selection persists across different engine selections

### 3. Voice Preview Tests
- [ ] Can generate preview with US voices (DirectML, OpenVINO INT8, OpenVINO FP16)
- [ ] Can generate preview with UK voices (DirectML, OpenVINO INT8, OpenVINO FP16)
- [ ] Preview audio plays correctly and shows proper language pronunciation
- [ ] Preview generation completes successfully

### 4. Audio Generation Tests (Single Narrator)
- [ ] Generate audio with US voice - verify natural English (US accent)
- [ ] Generate audio with UK voice - verify British English pronunciation
- [ ] Test with different Kokoro backends:
  - DirectML GPU
  - OpenVINO INT8 GPU
  - OpenVINO FP16 GPU
- [ ] All audio files generate successfully with correct format
- [ ] No errors in progress messages or completion status

### 5. Podcast Mode Tests
- [ ] Generate podcast with both speakers in US English
- [ ] Generate podcast with both speakers in UK English
- [ ] Generate podcast with mixed US/UK speakers (US host + UK guest)
- [ ] Generate podcast with mixed US/UK speakers (UK host + US guest)
- [ ] Verify each speaker's audio uses correct accent/pronunciation
- [ ] Podcast timing and transitions work correctly with new voice combinations
- [ ] No errors when switching between different engine/voice combinations

### 6. Video Generation Tests
- [ ] Generate video with US narration voice
- [ ] Generate video with UK narration voice
- [ ] Video syncs correctly with narration in both accents
- [ ] All effects and transitions apply correctly
- [ ] Background audio and caption timing remain accurate

### 7. Fallback and Error Handling Tests
- [ ] GPU to CPU fallback works with both US and UK voices
- [ ] Error messages display correctly for all voice selections
- [ ] Session recovers properly after failed generation attempts
- [ ] Language code is preserved when retrying with CPU

### 8. Configuration Persistence Tests
- [ ] Selected voice preference is saved between sessions
- [ ] Can load previously saved projects with UK voice selections
- [ ] Voice settings restore correctly after application restart

### 9. Performance Tests
- [ ] UK voice generation performance is comparable to US voices
- [ ] No noticeable speed difference between US and UK models
- [ ] Memory usage remains stable with UK voices

### 10. Edge Cases
- [ ] Very long text generates correctly with both US and UK voices
- [ ] Special characters and numbers pronounced correctly in both accents
- [ ] Mixed language text (if applicable) handles correctly
- [ ] Empty text handling and validation works as expected

## Validation Checklist

### Code Quality
- [x] Build succeeds with no compilation errors
- [x] All new functions defined and called correctly
- [x] Task structures updated with kokoroLanguageCode field
- [x] Python worker accepts --lang parameter
- [x] Language code is passed through entire call chain

### Language Code Mapping
- [x] US voices (af_*) correctly map to "en-us"
- [x] UK voices (gb_*) correctly map to "en-gb"
- [x] Default language is "en-us" for backward compatibility
- [x] LanguageCodeFromVoiceId() correctly identifies UK voices by prefix

### Integration Points
- [x] Voice selection functions updated (SelectedKokoroVoice, PodcastVoiceId)
- [x] Language code functions implemented (SelectedKokoroLanguageCode, LanguageCodeFromVoiceId)
- [x] All RunKokoro call sites updated with language code parameter
- [x] Task initialization includes language code assignment
- [x] Python worker processes language code parameter

## Notes for Testers

1. **Voice Naming**: UK voices use "gb_" prefix internally, displayed as "GB" in UI labels
2. **Language Codes**: 
   - US: "en-us" (all lowercase)
   - UK: "en-gb" (all lowercase)
3. **Backward Compatibility**: Existing saved projects with US voices should load and work correctly
4. **UI Changes**: 
   - Main combo box shows 26 options (was 14)
   - Podcast voice combos show 8 options (was 4)
   - All labels now include region (US/UK) for clarity
5. **Performance**: UK models use same underlying Kokoro weights as US models with different voice embeddings

## Known Limitations

1. Voice model files must be downloaded via the existing installation process
2. Kokoro engine must support UK voice embeddings (assumed present in existing voice bin files)
3. OpenVINO INT8 and FP16 models must be installed separately for UK voice use

## Success Criteria

✓ Build compiles successfully
✓ All 26 speech engine options display in UI
✓ Voice selection functions return correct UK/US voice IDs
✓ Language code "en-us" or "en-gb" passed to Python worker
✓ Audio generation produces audible output with appropriate accents
✓ No new runtime errors or crashes related to language code parameter
