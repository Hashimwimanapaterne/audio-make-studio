// Caption timings saved next to a narration WAV while the speech is generated.
#pragma once

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

struct CaptionCue
{
	double start = 0.0;
	double end = 0.0;
	std::string text;
};

inline std::vector<CaptionCue> ParseCaptions(const std::string& srt)
{
	std::vector<CaptionCue> cues;
	std::istringstream input(srt);
	std::string line;
	while (std::getline(input, line))
	{
		int h1, m1, s1, t1, h2, m2, s2, t2;
#ifdef _MSC_VER
		const int fields = sscanf_s(line.c_str(), "%d:%d:%d,%d --> %d:%d:%d,%d", &h1, &m1, &s1, &t1, &h2, &m2, &s2, &t2);
#else
		const int fields = std::sscanf(line.c_str(), "%d:%d:%d,%d --> %d:%d:%d,%d", &h1, &m1, &s1, &t1, &h2, &m2, &s2, &t2);
#endif
		if (fields != 8) continue;
		CaptionCue cue{ h1 * 3600.0 + m1 * 60.0 + s1 + t1 / 1000.0, h2 * 3600.0 + m2 * 60.0 + s2 + t2 / 1000.0, "" };
		while (std::getline(input, line))
		{
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.empty()) break;
			cue.text += (cue.text.empty() ? "" : "\n") + line;
		}
		cues.push_back(cue);
	}
	return cues;
}

inline std::string FormatCaptions(const std::vector<CaptionCue>& cues)
{
	const auto time = [](double seconds)
	{
		const long long ms = static_cast<long long>(seconds * 1000.0 + 0.5);
		char text[32]{};
		std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld,%03lld",
			ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
		return std::string(text);
	};
	std::string srt;
	for (size_t i = 0; i < cues.size(); ++i)
		srt += std::to_string(i + 1) + "\n" + time(cues[i].start) + " --> " + time(cues[i].end) + "\n" + cues[i].text + "\n\n";
	return srt;
}
