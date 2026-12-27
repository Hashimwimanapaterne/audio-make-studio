import argparse
import asyncio
import os
import re
import sys
import wave
from concurrent.futures import ThreadPoolExecutor

import numpy as np


def split_text(text, max_chars=400):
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


def parallel_jobs():
	"""How many chunks to synthesize at once: one for every four processor threads."""
	return max(1, min((os.cpu_count() or 1) // 4, 4))


def apply_speed(samples, speed):
	if speed <= 0:
		raise ValueError("Speech speed must be greater than zero")
	if abs(speed - 1.0) < 0.001 or samples.size < 2:
		return samples
	output_size = max(1, int(samples.size / speed))
	positions = np.arange(output_size, dtype=np.float64) * speed
	return np.interp(positions, np.arange(samples.size), samples).astype(np.float32)


def speech_segments(text, podcast, default_voice, host_voice, guest_voice):
	if not podcast:
		return [(text.strip(), default_voice)]
	segments = []
	current_voice = None
	current_text = []
	def flush():
		if current_text:
			body = " ".join(part.strip() for part in current_text if part.strip())
			if body:
				segments.append((body, current_voice))
			current_text.clear()
	for line_number, line in enumerate(text.splitlines(), 1):
		match = re.match(r"^\s*(Host|Guest)\s*:\s*(.*)$", line, re.IGNORECASE)
		if match:
			flush()
			current_voice = host_voice if match.group(1).lower() == "host" else guest_voice
			if match.group(2).strip():
				current_text.append(match.group(2).strip())
		elif line.strip():
			if current_voice is None:
				raise ValueError(f"Podcast line {line_number} must start with Host: or Guest:")
			current_text.append(line.strip())
	flush()
	if not segments:
		raise ValueError("Podcast script has no Host: or Guest: dialogue")
	return segments


def caption_lines(text, max_chars=80):
	lines = []
	current = ""
	for word in text.split():
		if current and len(current) + len(word) + 1 > max_chars:
			lines.append(current)
			current = word
		else:
			current = (current + " " + word).strip()
		if current.endswith((".", "!", "?")) and len(current) >= 20:
			lines.append(current)
			current = ""
	if current:
		lines.append(current)
	return lines


def srt_time(seconds):
	milliseconds = int(round(seconds * 1000))
	hours, milliseconds = divmod(milliseconds, 3600000)
	minutes, milliseconds = divmod(milliseconds, 60000)
	secs, milliseconds = divmod(milliseconds, 1000)
	return f"{hours:02}:{minutes:02}:{secs:02},{milliseconds:03}"


def write_captions(path, chunks):
	"""chunks is a list of (text, seconds) in the order the audio was written."""
	cues = []
	start = 0.0
	for text, seconds in chunks:
		lines = caption_lines(text)
		total = sum(len(line) for line in lines)
		position = start
		for line in lines:
			end = position + seconds * len(line) / total
			cues.append((position, end, line))
			position = end
		start += seconds
	with open(path, "w", encoding="utf-8") as output:
		for number, (begin, end, line) in enumerate(cues, 1):
			output.write(f"{number}\n{srt_time(begin)} --> {srt_time(end)}\n{line}\n\n")


def run_openvino(args, text):
	import soundfile as sf
	from optimum.intel.openvino import OVModelForTextToSpeechSeq2Seq

	device = "CPU" if args.cpu else "GPU"
	model = OVModelForTextToSpeechSeq2Seq.from_pretrained(args.model, device=device)
	segments = speech_segments(text, args.podcast, args.voice, args.host_voice, args.guest_voice)
	chunks = [(chunk, voice) for segment, voice in segments for chunk in split_text(segment)]
	if not chunks:
		raise ValueError("The text produced no speech batches")
	timings = []
	with sf.SoundFile(args.output, mode="w", samplerate=24000, channels=1, subtype="PCM_16") as output:
		for completed, (chunk, voice) in enumerate(chunks, 1):
			inputs = model.preprocess_input(chunk, voice=voice, lang_code=args.lang)
			audio = model.generate(**inputs)
			samples = audio.detach().cpu().numpy().astype(np.float32).reshape(-1)
			if samples.size == 0:
				raise RuntimeError("OpenVINO Kokoro returned an empty audio segment")
			samples = apply_speed(samples, args.speed)
			output.write(samples)
			timings.append((chunk, samples.size / 24000))
			print(f"PROGRESS {completed} {len(chunks)}", flush=True)
	write_captions(args.output + ".captions.srt", timings)


def run_onnx(args, text):
	import onnxruntime as ort
	from kokoro_onnx import Kokoro

	# The DirectML provider does not allow concurrent runs, so only the CPU works in parallel
	jobs = parallel_jobs() if args.cpu else 1

	def create_session(provider, provider_options=None):
		options = ort.SessionOptions()
		if jobs > 1:
			# Share the physical cores between the chunks running at once
			options.intra_op_num_threads = max(1, (os.cpu_count() or 1) // 2 // jobs)
		options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
		options.enable_mem_pattern = False
		options.log_severity_level = 3
		provider_spec = (provider, provider_options) if provider_options else provider
		return ort.InferenceSession(args.model, sess_options=options, providers=[provider_spec])

	def synthesize_in_parallel(engine):
		segments = speech_segments(text, args.podcast, args.voice, args.host_voice, args.guest_voice)
		chunks = [(chunk, voice) for segment, voice in segments for chunk in split_text(segment)]
		if not chunks:
			raise ValueError("The text produced no speech batches")

		def synthesize_chunk(item):
			chunk, voice = item
			# The same batches and pauses that create_stream produces
			style, _, batches = engine._prepare(chunk, voice, args.speed, args.lang, False, 0.25, 0.1)
			return np.concatenate([engine._create_batch(phonemes, style, args.speed, True, pause)[0]
				for phonemes, pause in batches])

		timings = []
		with wave.open(args.output, "wb") as output, ThreadPoolExecutor(jobs) as pool:
			output.setnchannels(1)
			output.setsampwidth(2)
			output.setframerate(24000)
			results = zip(chunks, pool.map(synthesize_chunk, chunks))
			for completed, ((chunk, _), samples) in enumerate(results, 1):
				pcm = np.clip(samples * 32767.0, -32768, 32767).astype("<i2")
				output.writeframes(pcm.tobytes())
				timings.append((chunk, pcm.size / 24000))
				print(f"PROGRESS {completed} {len(chunks)}", flush=True)
		write_captions(args.output + ".captions.srt", timings)

	async def synthesize(engine):
		segments = speech_segments(text, args.podcast, args.voice, args.host_voice, args.guest_voice)
		chunks = [(chunk, voice) for segment, voice in segments for chunk in split_text(segment)]
		total = sum(len(engine._prepare(chunk, voice, args.speed, args.lang, False, 0.25, 0.1)[2])
			for chunk, voice in chunks)
		timings = []
		if total < 1:
			raise ValueError("The text produced no speech batches")
		with wave.open(args.output, "wb") as output:
			output.setnchannels(1)
			output.setsampwidth(2)
			output.setframerate(24000)
			completed = 0
			for chunk, voice in chunks:
				frames = 0
				async for samples, sample_rate in engine.create_stream(
						chunk, voice, speed=args.speed, lang=args.lang):
					if sample_rate != 24000:
						raise RuntimeError("Kokoro returned an unsupported sample rate")
					pcm = np.clip(samples * 32767.0, -32768, 32767).astype("<i2")
					output.writeframes(pcm.tobytes())
					frames += pcm.size
					completed += 1
					print(f"PROGRESS {completed} {total}", flush=True)
				timings.append((chunk, frames / 24000))
		write_captions(args.output + ".captions.srt", timings)

	providers = ort.get_available_providers()
	if "CPUExecutionProvider" not in providers:
		raise RuntimeError("ONNX Runtime CPU provider is unavailable. Available providers: " + ", ".join(providers))

	if args.cpu:
		session = create_session("CPUExecutionProvider")
		engine = Kokoro.from_session(session, args.voices)
		if jobs > 1:
			synthesize_in_parallel(engine)
		else:
			asyncio.run(synthesize(engine))
		return

	provider = "DmlExecutionProvider"
	if provider not in providers:
		print(f"{provider} is unavailable. Available providers: " + ", ".join(providers),
			file=sys.stderr, flush=True)
		print("GPU_FAILED", flush=True)
		sys.exit(10)

	try:
		session = create_session(provider)
		if provider not in session.get_providers():
			raise RuntimeError(
				f"{provider} did not claim the Kokoro model; active providers: "
				+ ", ".join(session.get_providers())
			)
		engine = Kokoro.from_session(session, args.voices)
		asyncio.run(synthesize(engine))
	except Exception as gpu_error:
		print(f"DirectML GPU synthesis failed: {gpu_error}", file=sys.stderr, flush=True)
		print("GPU_FAILED", flush=True)
		sys.exit(10)


def main():
	parser = argparse.ArgumentParser()
	parser.add_argument("--model", required=True)
	parser.add_argument("--voices", required=True)
	parser.add_argument("--output", required=True)
	parser.add_argument("--voice", required=True)
	parser.add_argument("--speed", required=True, type=float)
	parser.add_argument("--lang", default="en-us")
	parser.add_argument("--cpu", action="store_true")
	parser.add_argument("--openvino", action="store_true")
	parser.add_argument("--podcast", action="store_true")
	parser.add_argument("--host-voice", default="af_sarah")
	parser.add_argument("--guest-voice", default="am_michael")
	args = parser.parse_args()
	text = sys.stdin.buffer.read().decode("utf-8")
	if not text.strip():
		raise ValueError("No text was provided for synthesis")
	if args.podcast:
		speech_segments(text, True, args.voice, args.host_voice, args.guest_voice)

	if args.openvino:
		if args.cpu:
			run_openvino(args, text)
			return
		try:
			run_openvino(args, text)
		except Exception as gpu_error:
			print(f"OpenVINO GPU synthesis failed: {gpu_error}", file=sys.stderr, flush=True)
			print("GPU_FAILED", flush=True)
			sys.exit(10)
		return
	run_onnx(args, text)


if __name__ == "__main__":
	try:
		main()
	except Exception as error:
		print(f"Kokoro error: {error}", file=sys.stderr, flush=True)
		raise
