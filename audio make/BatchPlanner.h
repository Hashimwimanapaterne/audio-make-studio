// Splits a long scene timeline into small batches so that FFmpeg never has to
// hold hundreds of inputs in memory. Each batch is rendered to its own video
// file and the files are then joined without re-encoding.
#pragma once

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

// How many parts to render at once. Each FFmpeg job gets about four processor
// threads and 2 GB of free memory, and 1 GB is left for the rest of the system.
inline size_t ParallelRenderJobs(unsigned processorThreads, unsigned long long freeBytes)
{
	constexpr unsigned long long GB = 1024ULL * 1024 * 1024;
	const unsigned long long byMemory = freeBytes > GB ? (freeBytes - GB) / (2 * GB) : 0;
	const unsigned long long byProcessor = processorThreads / 4;
	return static_cast<size_t>((std::max)(1ULL, (std::min)({ byProcessor, byMemory, 6ULL })));
}

struct BatchScene
{
	std::wstring quotedPath;   // already quoted for the command line
	bool isVideo = false;
	double trimStart = 0.0;
	double trimEnd = 0.0;
	std::wstring filters;      // scaling, cropping and brightness for this scene
	double duration = 0.0;     // seconds, including the outgoing transition
};

struct RenderBatch
{
	std::wstring inputs;       // FFmpeg input arguments
	std::wstring graph;        // filter graph ending in [batch]
	long long firstFrame = 0;  // position on the whole timeline
	long long frames = 0;      // frames this batch contributes
};

inline std::vector<RenderBatch> PlanRenderBatches(const std::vector<BatchScene>& allScenes,
	double transitionSeconds, const std::wstring& transitionName, double totalSeconds, size_t batchSize)
{
	constexpr double Fps = 30.0;
	// Work in whole frames so that rounding never accumulates between batches.
	const long long totalFrames = std::llround(totalSeconds * Fps);
	std::vector<BatchScene> scenes;
	std::vector<long long> starts;
	double position = 0.0;
	for (size_t i = 0; i < allScenes.size(); ++i)
	{
		const double next = position + allScenes[i].duration - (i + 1 < allScenes.size() ? transitionSeconds : 0.0);
		const long long start = (std::min)(totalFrames, static_cast<long long>(std::llround(position * Fps)));
		const long long end = i + 1 < allScenes.size()
			? (std::min)(totalFrames, static_cast<long long>(std::llround(next * Fps))) : totalFrames;
		if (end > start)
		{
			scenes.push_back(allScenes[i]);
			starts.push_back(start);
		}
		position = next;
	}
	starts.push_back(totalFrames);

	long long overlap = std::llround(transitionSeconds * Fps);
	for (size_t i = 0; i < scenes.size(); ++i)
		overlap = (std::min)(overlap, starts[i + 1] - starts[i]);
	const auto length = [&](size_t i)
	{
		return starts[i + 1] - starts[i] + (i + 1 < scenes.size() ? overlap : 0);
	};

	std::vector<RenderBatch> batches;
	for (size_t first = 0; first < scenes.size(); first += batchSize)
	{
		const size_t end = (std::min)(scenes.size(), first + batchSize);
		// The previous scene's tail is needed to draw the transition into this batch.
		const bool hasTail = first > 0 && overlap > 0;
		const size_t begin = hasTail ? first - 1 : first;
		RenderBatch batch;
		batch.firstFrame = starts[first];
		batch.frames = starts[end] - starts[first];
		std::wostringstream inputs, graph;
		inputs << std::fixed << std::setprecision(3);
		graph << std::fixed << std::setprecision(6);
		for (size_t i = begin; i < end; ++i)
		{
			const BatchScene& scene = scenes[i];
			const size_t input = i - begin;
			const long long frames = length(i);
			const double seconds = frames / Fps;
			const bool trimmed = scene.isVideo && scene.trimEnd > scene.trimStart;
			if (trimmed)
				inputs << L" -ss " << scene.trimStart << L" -t " << (scene.trimEnd - scene.trimStart);
			else if (scene.isVideo)
				inputs << L" -ss " << (std::max)(0.0, scene.trimStart) << L" -stream_loop -1 -t " << seconds;
			else
				inputs << L" -framerate 30";
			inputs << L" -i " << scene.quotedPath;

			graph << L"[" << input << L":v]" << scene.filters << L",setsar=1,format=yuv420p";
			if (!scene.isVideo)
				graph << L",loop=loop=" << frames << L":size=1:start=0,setpts=N/(30*TB)";
			else if (trimmed)
				graph << L",tpad=stop_mode=clone:stop_duration=" << (std::max)(0.0, seconds - (scene.trimEnd - scene.trimStart));
			graph << L",fps=30,settb=AVTB,trim=";
			if (hasTail && i == begin) graph << L"start_frame=" << (frames - overlap) << L":";
			graph << L"end_frame=" << frames << L",setpts=PTS-STARTPTS[v" << input << L"];";
		}

		const size_t count = end - begin;
		std::wstring last = L"v0";
		if (count > 1 && overlap > 0)
		{
			for (size_t input = 1; input < count; ++input)
			{
				const long long offset = starts[begin + input] - starts[first];
				const std::wstring label = L"x" + std::to_wstring(input);
				graph << L"[" << last << L"][v" << input << L"]xfade=transition=" << transitionName
					<< L":duration=" << overlap / Fps << L":offset=" << (std::max)(0LL, offset) / Fps
					<< L"[" << label << L"];";
				last = label;
			}
		}
		else if (count > 1)
		{
			for (size_t input = 0; input < count; ++input) graph << L"[v" << input << L"]";
			graph << L"concat=n=" << count << L":v=1:a=0[joined];";
			last = L"joined";
		}
		graph << L"[" << last << L"]null[batch]";
		batch.inputs = inputs.str();
		batch.graph = graph.str();
		batches.push_back(std::move(batch));
	}
	return batches;
}
