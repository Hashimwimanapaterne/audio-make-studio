import argparse
import re
import sys
import wave

import numpy as np
import torch
from transformers import AutoTokenizer, VitsModel


def split_text(text, max_chars=180):
	chunks = []
	current = ""
	for sentence in re.split(r"(?<=[.!?])\s+", text.strip()):
		while len(sentence) > max_chars:
			break_at = sentence.rfind(" ", 0, max_chars + 1)
			if break_at <= 0:
				break_at = max_chars
			part, sentence = sentence[:break_at].strip(), sentence[break_at:].strip()
			if current:
				chunks.append(current)
				current = ""
			if part:
				chunks.append(part)
		if not sentence:
			continue
		if current and len(current) + len(sentence) + 1 > max_chars:
			chunks.append(current)
			current = sentence
		else:
			current = (current + " " + sentence).strip()
	if current:
		chunks.append(current)
	return chunks


def change_speed(samples, speed):
	if speed <= 0:
		raise ValueError("Speech speed must be greater than zero")
	if abs(speed - 1.0) < 0.001 or samples.size < 2:
		return samples
	output_size = max(1, int(samples.size / speed))
	positions = np.arange(output_size, dtype=np.float64) * speed
	return np.interp(positions, np.arange(samples.size), samples).astype(np.float32)


def main():
	parser = argparse.ArgumentParser()
	parser.add_argument("--model", required=True)
	parser.add_argument("--text-file", required=True)
	parser.add_argument("--output", required=True)
	parser.add_argument("--speed", type=float, default=1.0)
	args = parser.parse_args()

	with open(args.text_file, "r", encoding="utf-8-sig") as source:
		text = source.read().strip()
	if not text:
		raise ValueError("No text was provided for synthesis")

	chunks = split_text(text)
	if not chunks:
		raise ValueError("The text produced no speech batches")

	torch.manual_seed(0)
	tokenizer = AutoTokenizer.from_pretrained(args.model, local_files_only=True)
	model = VitsModel.from_pretrained(args.model, local_files_only=True)
	model.eval()
	sample_rate = model.config.sampling_rate
	if not sample_rate or sample_rate <= 0:
		raise RuntimeError("The Kinyarwanda model has an invalid sample rate")

	with wave.open(args.output, "wb") as output:
		output.setnchannels(1)
		output.setsampwidth(2)
		output.setframerate(24000)
		for completed, chunk in enumerate(chunks, 1):
			inputs = tokenizer(chunk, return_tensors="pt")
			with torch.inference_mode():
				audio = model(**inputs).waveform[0].cpu().numpy().astype(np.float32)
			if audio.size == 0:
				raise RuntimeError("The Kinyarwanda model returned empty audio")
			if sample_rate != 24000:
				target_size = max(1, round(audio.size * 24000 / sample_rate))
				positions = np.arange(target_size, dtype=np.float64) * sample_rate / 24000
				audio = np.interp(positions, np.arange(audio.size), audio).astype(np.float32)
			audio = change_speed(audio, args.speed)
			pcm = np.clip(audio * 32767.0, -32768, 32767).astype("<i2")
			output.writeframes(pcm.tobytes())
			print(f"PROGRESS {completed} {len(chunks)}", flush=True)


if __name__ == "__main__":
	try:
		main()
	except Exception as error:
		print(f"Kinyarwanda TTS error: {error}", file=sys.stderr, flush=True)
		raise
