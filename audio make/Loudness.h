// Makes speech louder without clipping: apply gain, then turn down only the
// short moments that would exceed the ceiling.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

class PeakLimiter
{
public:
	static constexpr double Ceiling = 0.891 * 32767.0;   // -1 dBFS

	// blockSamples is about 5 ms of audio. Feed every block's peak before processing.
	PeakLimiter(double gain, size_t blockSamples) : gain_(gain), block_(blockSamples) {}

	void AddPeak(const short* samples, size_t count)
	{
		int peak = 0;
		for (size_t i = 0; i < count; ++i) peak = (std::max)(peak, std::abs(static_cast<int>(samples[i])));
		const double level = peak * gain_;
		blocks_.push_back(level > Ceiling ? Ceiling / level : 1.0);
	}

	// Turn the block limits into a smooth curve that never exceeds any of them.
	void Prepare()
	{
		edges_.assign(blocks_.size() + 1, 1.0);
		for (size_t i = 0; i < blocks_.size(); ++i)
		{
			edges_[i] = (std::min)(edges_[i], blocks_[i]);
			edges_[i + 1] = blocks_[i];
		}
		constexpr double Release = 1.06;   // about 0.5 dB per block
		constexpr double Attack = 1.25;
		for (size_t i = 1; i < edges_.size(); ++i) edges_[i] = (std::min)(edges_[i], edges_[i - 1] * Release);
		for (size_t i = edges_.size() - 1; i > 0; --i) edges_[i - 1] = (std::min)(edges_[i - 1], edges_[i] * Attack);
	}

	short Process(short sample, size_t index) const
	{
		const size_t block = (std::min)(index / block_, blocks_.size() - 1);
		const double position = static_cast<double>(index - block * block_) / block_;
		const double limit = edges_[block] + (edges_[block + 1] - edges_[block]) * (std::min)(position, 1.0);
		const double value = std::round(sample * gain_ * limit);
		return static_cast<short>((std::max)(-32768.0, (std::min)(32767.0, value)));
	}

private:
	double gain_;
	size_t block_;
	std::vector<double> blocks_;
	std::vector<double> edges_;
};
