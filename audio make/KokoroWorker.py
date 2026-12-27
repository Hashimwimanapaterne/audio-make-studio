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


def remove_conv_transpose(source, target):
	"""Writes a copy of the model that has no ConvTranspose nodes.

	DirectML rejects Kokoro's ConvTranspose nodes on some GPUs (error 80070057). Each one is
	replaced by the equivalent: zeros inserted between the input steps, then a plain Conv.
	"""
	import onnx
	from onnx import helper, numpy_helper

	model = onnx.load(source)
	graph = model.graph
	weights = {item.name: item for item in graph.initializer}
	nodes = []
	added = []

	def constant(name, values):
		added.append(numpy_helper.from_array(np.asarray(values, dtype=np.int64), name))
		return name

	for node in graph.node:
		if node.op_type != "ConvTranspose":
			nodes.append(node)
			continue
		attributes = {item.name: helper.get_attribute_value(item) for item in node.attribute}
		kernel = list(attributes.get("kernel_shape", []))
		if len(kernel) != 1 or attributes.get("dilations", [1]) != [1] or node.input[1] not in weights:
			raise ValueError("Unsupported ConvTranspose node " + node.name)
		kernel = kernel[0]
		stride = attributes.get("strides", [1])[0]
		group = attributes.get("group", 1)
		begin, end = attributes.get("pads", [0, 0])
		extra = attributes.get("output_padding", [0])[0]
		prefix = node.name + "/plain"

		# [inputs, outputs per group, kernel] becomes [outputs, inputs per group, kernel], reversed
		weight = numpy_helper.to_array(weights[node.input[1]])
		inputs, outputs = weight.shape[0], weight.shape[1]
		flipped = weight.reshape(group, inputs // group, outputs, kernel).transpose(0, 2, 1, 3)
		flipped = flipped.reshape(group * outputs, inputs // group, kernel)[:, :, ::-1]
		added.append(numpy_helper.from_array(np.ascontiguousarray(flipped), prefix + "/weight"))

		data = node.input[0]
		if stride > 1:
			nodes.append(helper.make_node("Unsqueeze", [data, constant(prefix + "/axis", [3])], [prefix + "/column"]))
			nodes.append(helper.make_node("Sub", [prefix + "/column", prefix + "/column"], [prefix + "/zeros"]))
			nodes.append(helper.make_node("Concat", [prefix + "/column"] + [prefix + "/zeros"] * (stride - 1),
				[prefix + "/spread"], axis=3))
			nodes.append(helper.make_node("Reshape", [prefix + "/spread", constant(prefix + "/shape", [0, 0, -1])],
				[prefix + "/long"]))
			nodes.append(helper.make_node("Slice", [prefix + "/long", constant(prefix + "/start", [0]),
				constant(prefix + "/end", [1 - stride]), constant(prefix + "/slice_axis", [2])], [prefix + "/data"]))
			data = prefix + "/data"
		nodes.append(helper.make_node("Conv", [data, prefix + "/weight"] + list(node.input[2:]), list(node.output),
			name=prefix, group=group, kernel_shape=[kernel], strides=[1], dilations=[1],
			pads=[kernel - 1 - begin, kernel - 1 - end + extra]))

	del graph.node[:]
	graph.node.extend(nodes)
	graph.initializer.extend(added)
	used = {name for node in graph.node for name in node.input} | {item.name for item in graph.output}
	kept = [item for item in graph.initializer if item.name in used]
	del graph.initializer[:]
	graph.initializer.extend(kept)
	onnx.save(model, target + ".part")
	os.replace(target + ".part", target)


def gpu_model_path(model):
	"""The rewritten model for DirectML, built once. Falls back to the original model."""
	target = os.path.splitext(model)[0] + ".dml-v1.onnx"
	try:
		if not os.path.exists(target) or os.path.getmtime(target) < os.path.getmtime(model):
			remove_conv_transpose(model, target)
		return target
	except Exception as error:
		print(f"Could not prepare the GPU model: {error}", file=sys.stderr, flush=True)
		return model


def run_onnx(args, text):
	import onnxruntime as ort
	from kokoro_onnx import Kokoro

	# The DirectML provider does not allow concurrent runs, so only the CPU works in parallel
	jobs = parallel_jobs() if args.cpu else 1

	def create_session(provider, model_path, provider_options=None):
		options = ort.SessionOptions()
		if jobs > 1:
			# Share the physical cores between the chunks running at once
			options.intra_op_num_threads = max(1, (os.cpu_count() or 1) // 2 // jobs)
		options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
		options.enable_mem_pattern = False
		options.log_severity_level = 3
		provider_spec = (provider, provider_options) if provider_options else provider
		return ort.InferenceSession(model_path, sess_options=options, providers=[provider_spec])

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
		session = create_session("CPUExecutionProvider", args.model)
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
		session = create_session(provider, gpu_model_path(args.model))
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
