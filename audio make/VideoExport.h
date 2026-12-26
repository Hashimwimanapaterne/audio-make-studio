#pragma once

#include <string>

namespace AudioMake
{
	// Returns an empty string on success; otherwise returns a user-readable error.
	// Captions are timed proportionally across the WAV duration; word-level alignment
	// is not available because no speech-recognition timing data is supplied.
	std::wstring ExportNarratedVideo(
		const std::wstring& wavPath,
		const std::wstring& narrationText,
		const std::wstring& wikimediaSearchTerm,
		const std::wstring& ffmpegPath,
		const std::wstring& outputMp4Path);
}
