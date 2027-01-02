"""Record SteamVR or updated simulator stereo video with a separate motion replay.

Ordinary recording is passive. An explicit --input-plan can add a bounded
controller test sequence on a supporting backend; it is never enabled by default.
Requires the game already running and the matching recorder. Never captures the
desktop, changes graphics settings or switches runtimes.
"""
from __future__ import annotations
import argparse
import bisect
import html
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT=Path(__file__).resolve().parent.parent
# A microphone the recorder may open: Windows' default one, or an endpoint ID from wuwa-recorder.exe --list-microphones.
MICROPHONE=re.compile(r'default|\{[0-9.]{1,40}\}\.\{[0-9A-Fa-f-]{36}\}')
SIDECAR_BYTE_LIMIT=64*1024*1024
MOTION_OUTPUT_BYTE_LIMIT=60*1024*1024
# Source captures can exceed encoded FPS (and 300 s at 60 FPS is already
# 18,000 rows). This separate safety bound leaves pacing headroom without
# relaxing motion-row or byte limits or claiming encoded-frame identity.
FRAME_ROW_LIMIT=60000
# A video part may run for up to an hour (4.0.1): starting the recorder anew every 5 minutes froze the game for 1 to 15 s
# on a full graphics card, and about 4 s went unrecorded each time. The mod writes camera data for 300 s and 60 MB at most,
# so a longer recording has it in pieces: motion.jsonl, motion-2.jsonl and so on, each with its own replay page.
LONGEST_PART,PIECE_SECONDS=3600,240
spec=importlib.util.spec_from_file_location("wuwa_live",Path(__file__).with_name("wuwa-test.py"))
live=importlib.util.module_from_spec(spec)
spec.loader.exec_module(live)


def read_rows(path: Path, limit=12000, diagnostics=None):
    if diagnostics is None: diagnostics={}
    diagnostics.update(missing=not path.is_file(),bytes_read=0,invalid_rows=0,invalid_line_numbers=[])
    if diagnostics['missing']: return []
    if path.stat().st_size>SIDECAR_BYTE_LIMIT: raise ValueError("Recording sidecar exceeds size limit")
    rows=[]
    with path.open('rb') as source:
        line_number=0
        while True:
            line=source.readline(SIDECAR_BYTE_LIMIT+1)
            if not line: break
            line_number+=1
            start=diagnostics['bytes_read']
            diagnostics['bytes_read']+=len(line)
            if diagnostics['bytes_read']>SIDECAR_BYTE_LIMIT: raise ValueError("Recording sidecar exceeds size limit")
            try: row=json.loads(line)
            except (ValueError,UnicodeError): row=None
            if not isinstance(row,dict):
                diagnostics['invalid_rows']+=1
                if len(diagnostics['invalid_line_numbers'])<8: diagnostics['invalid_line_numbers'].append(line_number)
                continue  # Keep usable rows, but make the coverage gap explicit.
            rows.append(row)
            diagnostics['last_row_start_byte']=start
            if len(rows)>limit: raise ValueError("Recording row limit exceeded")
    return rows


def frame_rows(path, between=None, diagnostics=None):
    """The video's frame rows; between: only those captured from one wall-clock time (ms) up to another."""
    if between is None: return read_rows(path,limit=FRAME_ROW_LIMIT,diagnostics=diagnostics)
    diagnostics.update(missing=not path.is_file(),bytes_read=0,invalid_rows=0,invalid_line_numbers=[])
    if diagnostics['missing']: return []
    rows=[]
    with path.open('rb') as source:
        for number,line in enumerate(source,1):
            diagnostics['bytes_read']+=len(line)
            try: row=json.loads(line); at=row['capture_begin_ms']
            except (ValueError,UnicodeError,KeyError,TypeError):
                diagnostics['invalid_rows']+=1
                if len(diagnostics['invalid_line_numbers'])<8: diagnostics['invalid_line_numbers'].append(number)
                continue
            if at>=between[1]: break
            if at>=between[0]: rows.append(row)
            if len(rows)>FRAME_ROW_LIMIT: raise ValueError("Recording row limit exceeded")
    return rows


def piece_name(name, piece):
    """motion.jsonl, motion-2.jsonl, ...; replay.html, replay-2.html, ..."""
    stem,dot,ending=name.partition('.')
    return name if piece==1 else f'{stem}-{piece}{dot}{ending}'


def save_json(path, data):
    """On the disk itself and whole when this returns: a PC that crashes leaves no file of zeros (1 Jan 2027)."""
    beside=path.with_name(path.name+'.new')
    with beside.open('w',encoding='utf-8') as file:
        file.write(json.dumps(data,indent=2)); file.flush(); os.fsync(file.fileno())
    os.replace(beside,path)


def correlate(frames, motion):
    """Nearest timestamp is an estimate; never label stale telemetry current."""
    samples=sorted((r for r in motion if r.get("type")=="frame" and isinstance(r.get("unix_ms"),(int,float))),key=lambda r:r["unix_ms"])
    stamps=[r["unix_ms"] for r in samples]
    output=[]
    for frame in frames:
        at=frame["capture_begin_ms"]
        i=bisect.bisect_left(stamps,at)
        candidates=[j for j in (i-1,i) if 0<=j<len(samples)]
        nearest=min(candidates,key=lambda j:abs(stamps[j]-at)) if candidates else None
        error=stamps[nearest]-at if nearest is not None else None
        output.append({"time":frame["video_seconds"],"capture_span_ms":frame["capture_end_ms"]-at,
            "sample_delta_ms":error,"sample":samples[nearest] if error is not None and abs(error)<=125 else None})
    return output


def compact_timeline(timeline):
    """Store each selected source observation once, without merging equal rows.

    Video timestamps can select the same camera sample several times. Repeating
    its constructor matrices in HTML can multiply the bounded sidecar size.
    References preserve the original nearest-sample selection and its age.
    """
    frames, samples, indices = [], [], {}
    for row in timeline:
        frame = {key: value for key, value in row.items() if key != 'sample'}
        sample = row['sample']
        index = None
        if sample is not None:
            key = id(sample)
            if key not in indices:
                indices[key] = len(samples)
                samples.append(sample)
            index = indices[key]
        frame['sample_index'] = index
        frames.append(frame)
    return {'version': 2, 'frames': frames, 'samples': samples}


def motion_coverage(rows, diagnostics):
    warnings=[]
    headers=[r for r in rows if r.get('type')=='header']
    endings=[r for r in rows if r.get('type')=='recording_end']
    ending=endings[0] if len(endings)==1 else None
    finalized=False
    if diagnostics.get('missing'):
        warnings.append('Motion sidecar is unavailable; camera/input coverage cannot be confirmed.')
    elif not endings:
        warnings.append('Motion recording has no recording_end marker; it may be an older recording or have stopped before finalization. Coverage is unconfirmed.')
    elif len(endings)!=1 or rows[-1] is not ending:
        warnings.append('Motion recording has multiple or nonterminal recording_end markers; coverage is unconfirmed.')
    elif (len(headers)!=1 or not isinstance(headers[0].get('id'),str) or not headers[0]['id']
          or headers[0]['id']!=ending.get('id')):
        warnings.append('Motion recording header/end identities do not match; coverage is unconfirmed.')
    else:
        counts={name:sum(r.get('type')==kind for r in rows) for name,kind in (('rows','frame'),('render_rows','render_stage0'))}
        fields_ok=(type(ending.get('version')) is int and ending['version']==1
                   and all(type(ending.get(name)) is int and ending[name]>=0 for name in (*counts,'bytes_before_footer','byte_limit'))
                   and 0<ending['byte_limit']<=MOTION_OUTPUT_BYTE_LIMIT
                   and type(ending.get('truncated')) is bool and type(ending.get('render_stage0_truncated')) is bool
                   and isinstance(ending.get('reason'),str) and isinstance(ending.get('error'),str))
        if not fields_ok:
            warnings.append('Motion recording end marker is invalid; coverage is unconfirmed.')
        elif (any(ending[name]!=count for name,count in counts.items())
              or ending['bytes_before_footer']!=diagnostics.get('last_row_start_byte')
              or diagnostics['bytes_read']>ending['byte_limit']):
            warnings.append('Motion recording end counts or byte accounting do not match the sidecar; coverage is unconfirmed.')
        else:
            finalized=True
    if diagnostics.get('invalid_rows'):
        warnings.append(f"Motion sidecar contains {diagnostics['invalid_rows']} unreadable row(s); usable observations were retained and coverage is partial.")
    truncated=ending.get('truncated') if ending and type(ending.get('truncated')) is bool else None
    if truncated:
        warnings.append('Motion recording was truncated ('+str(ending.get('reason','unknown'))+'); later camera/input or render observations may be missing.')
    if ending and ending.get('render_stage0_truncated') is True:
        warnings.append('Render-stage diagnostics reached their row cap; later render-stage observations are missing.')
    if ending and ending.get('error'):
        warnings.append('Motion writer reported: '+str(ending['error']))
    return dict(status='unavailable' if diagnostics.get('missing') else 'partial' if warnings else 'finalized',
                writer_finalized=finalized,truncated=truncated,end=ending,reader=diagnostics,warnings=warnings)


def make_replay(folder: Path, piece=1, between=None):
    """piece, between: one piece of a longer recording's camera data and the wall-clock time (ms) it covers."""
    frame_reads,motion_reads={},{}
    frames=frame_rows(folder/"frames.jsonl",between,frame_reads)
    motion=read_rows(folder/piece_name("motion.jsonl",piece),diagnostics=motion_reads)
    timeline=correlate(frames,motion)
    coverage=motion_coverage(motion,motion_reads)
    warnings=list(coverage['warnings'])
    input_report = None
    if (folder/'input-sequence.json').is_file():
        input_report = json.loads((folder/'input-sequence.json').read_text(encoding='utf-8'))
        warnings.append('This recording includes a requested automated controller sequence. '
            'See input-sequence.json and the separate input_sequence observations in motion.jsonl. '
            'Compare raw, synthetic and delivered inputs; hook delivery does not prove a game action or menu change.')
    if frame_reads['missing']: warnings.append('Video frame timing sidecar is unavailable; timestamp matching is unavailable.')
    if frame_reads['invalid_rows']: warnings.append(f"Video frame timing sidecar contains {frame_reads['invalid_rows']} unreadable row(s); alignment coverage is partial.")
    # Data is embedded as JSON, never interpolated into executable JavaScript.
    payload=compact_timeline(timeline)
    data=json.dumps(payload,separators=(",",":"),ensure_ascii=True).replace("<","\\u003c")
    template=Path(__file__).with_name("recording-replay.html").read_text(encoding="utf-8")
    if between is not None and frames:
        clock=lambda seconds: f'{int(seconds)//60}:{int(seconds)%60:02d}'
        pages=[f'<a href="{piece_name("replay.html",n)}">{words}</a>' for n,words in ((piece-1,'before it'),(piece+1,'after it')) if n>=1]
        where=f'<aside id="recording-piece"><p>The camera data on this page covers {clock(frames[0]["video_seconds"])} to {clock(frames[-1]["video_seconds"])} of the video. Other pages: {", ".join(pages)}.</p></aside>'
        template=template.replace('<video id="video"',where+'<video id="video"',1)
    if warnings:
        notice='<aside id="recording-coverage" role="status"><strong>Recording coverage warning</strong><p>'+'</p><p>'.join(html.escape(warning) for warning in warnings)+'</p></aside>'
        template=template.replace('<video id="video"',notice+'<video id="video"',1)
    (folder/piece_name("replay.html",piece)).write_text(template.replace("__TIMELINE_JSON__",data),encoding="utf-8")
    report={"video_frames":len(timeline),"source_samples":len(timeline),
            "frame_count_note":"Counts submitted source captures; the encoder may repeat/drop frames at the target rate.",
            "matched_samples":sum(r["sample"] is not None for r in timeline),
            "embedded_unique_samples":len(payload['samples']),
            "embedded_data_bytes":len(data.encode('utf-8')),
            "alignment":"nearest wall-clock sample within 125 ms; not exact GPU frame synchronization",
            "motion_coverage":coverage,"warnings":warnings,"input_sequence":input_report}
    metadata_path = folder/'recording.json'
    if metadata_path.is_file():
        metadata = json.loads(metadata_path.read_text(encoding='utf-8'))
        report['purpose'] = metadata.get('purpose')
        report['input_context'] = metadata.get('input_context')
    if between is not None: report.update(piece=piece,from_s=frames[0]['video_seconds'] if frames else None,to_s=frames[-1]['video_seconds'] if frames else None)
    if piece==1: save_json(folder/"replay.json",report)
    return report


def scene_module():
    """Scene info (1.2.6): what the game showed, as scene.txt."""
    scene_spec=importlib.util.spec_from_file_location("wuwa_scene",Path(__file__).with_name("wuwa_scene.py"))
    module=importlib.util.module_from_spec(scene_spec); scene_spec.loader.exec_module(module)
    return module


class Motion:
    """The mod's camera data for one recording. Up to 290 s it is one file, as it always was. A longer recording starts a
    new one every PIECE_SECONDS on a thread of its own, and copies and prepares each finished piece while the video runs on."""
    def __init__(self, client, output, seconds, side_by_side=True, piece_seconds=None):
        self.client,self.output,self.side_by_side=client,output,side_by_side
        self.piece_seconds=piece_seconds or PIECE_SECONDS
        self.long=seconds>290; self.lease=300 if self.long else min(300,seconds+10)
        self.pieces=[]; self.reports=[]; self.scenes=[]; self.seen=None; self.current=None; self.ended=threading.Event(); self.thread=None; self.trouble=[]
        self.begin()
        if self.long:
            self.thread=threading.Thread(target=self.turn,name='camera-pieces',daemon=True); self.thread.start()

    def begin(self):
        reply=self.client.request("record_motion",seconds=self.lease)
        recording=reply.get("recording")
        if not recording or not recording.get("id"): raise RuntimeError("Backend did not confirm motion recording")
        self.current=dict(recording,from_ms=int(time.time()*1000))

    def end(self):
        if self.current is None: return None
        piece,self.current=self.current,None
        try: self.client.request("record_motion",seconds=0,recording_id=piece["id"])
        except (OSError,RuntimeError,TimeoutError): pass  # Game exit closes the file; lease is bounded.
        piece['to_ms']=int(time.time()*1000); self.pieces.append(piece)
        return piece

    def turn(self):
        while not self.ended.wait(self.piece_seconds if self.current else 10):
            # A piece that cannot start (the game hangs for a moment) is asked for again: the video goes on without it.
            piece=self.end()
            try: self.begin()
            except (OSError,RuntimeError,TimeoutError,ValueError) as problem: self.trouble.append(str(problem)[:200])
            if piece:
                try: self.keep(piece,len(self.pieces))
                except (OSError,RuntimeError,ValueError,KeyError) as problem: self.trouble.append(str(problem)[:200])

    def keep(self, piece, number, window=True):
        """One finished piece into the recording's folder, with its scene changes and its replay page."""
        source=Path(piece["path"]).resolve()
        expected=(self.client.profile/"recordings").resolve()
        if source.parent!=expected or source.suffix!=".jsonl": raise RuntimeError("Unexpected sidecar path")
        if not source.is_file() or not self.output.is_dir(): return
        target=self.output/piece_name("motion.jsonl",number)
        shutil.copyfile(source,target); piece['kept']=True
        try:  # never fails the recording
            scenes=scene_module(); self.seen=self.seen or ({}, {"map": None, "pawn": None})
            self.scenes+=scenes.events(target,scenes.started_at(self.output),self.seen)
        except (OSError,ValueError,AttributeError,ImportError,TypeError): pass
        if self.side_by_side and window: self.reports.append(make_replay(self.output,number,(piece['from_ms'],piece['to_ms'])))

    def finish(self):
        """After the video: the last piece. Returns the report for replay.json, or None when the page is still to be made."""
        self.ended.set()
        if self.thread: self.thread.join(90)
        piece=self.end()
        if piece:
            try: self.keep(piece,len(self.pieces),self.long)
            except (OSError,RuntimeError,ValueError,KeyError) as problem:
                if not self.long: raise
                self.trouble.append(str(problem)[:200])
        if self.scenes:
            try: scene_module().save(self.output,self.scenes)
            except (OSError,ValueError,AttributeError,ImportError): pass
        if not self.reports: return None
        first=dict(self.reports[0])
        first['pieces']=[{key:report.get(key) for key in ('piece','from_s','to_s','matched_samples','source_samples','warnings')} for report in self.reports]
        if self.trouble: first['motion_trouble']=self.trouble[:20]
        return first


# Pixels per eye. 1536 and 2048 are SteamVR only: 2048 makes a 4096x2048 side-by-side video, the
# widest H.264 allows; the simulator recorder stops at 1280.
EYE_WIDTHS = (720, 1024, 1280, 1536, 2048)
# Recording styles and the video each one writes. left_eye / right_eye: that eye's whole view, as wide as the
# side-by-side video's (the showcase crop gives up some for its 16:9 shape and steadying room).
STYLES = ('sbs', 'showcase', 'left_eye', 'right_eye')
VIDEO = {'sbs': 'clean-sbs.mp4', 'showcase': 'showcase.mp4', 'left_eye': 'left-eye.mp4', 'right_eye': 'right-eye.mp4'}


def recorder_command(args, client):
    source=getattr(args,'source','auto')
    if source not in ('auto','steamvr','simulator'): raise ValueError('Choose auto, steamvr or simulator recording')
    style=getattr(args,'style','sbs')
    if style not in STYLES: raise ValueError('Choose the sbs, showcase, left_eye or right_eye recording style')
    runtime=None
    legacy_simulator=False
    if source != 'steamvr':
        path=client.simulator/'runtime_status.json'
        try:
            runtime=live.fresh_json(path)
            # Pre-video simulator builds publish a fresh preview status without
            # PID identity. Do not treat that as SteamVR, or capture an unbound
            # process. Give an actionable upgrade message before starting any
            # motion lease or encoder. Explicit SteamVR remains available when
            # another app owns this legacy preview.
            legacy_simulator=('runtime_pid' not in runtime and
                all(key in runtime for key in ('frame_count','preview_width','preview_height','session_state')) and
                path.stat().st_mtime >= client.created)
            if runtime.get('runtime_pid') != client.pid or path.stat().st_mtime < client.created:
                runtime=None
        except (OSError,ValueError,RuntimeError): runtime=None
    if legacy_simulator:
        raise RuntimeError('An older OpenXR Simulator is running without video capture. Close WuWa and its injector, '
            'choose Use this package\'s simulator in the launcher, then relaunch. '
            'Updating the WuWa backend alone does not update the active simulator. No runtime was changed.')
    if source=='simulator' or (source=='auto' and runtime is not None):
        if runtime is None: raise RuntimeError('No current simulator status for this game process')
        # The showcase view steadies with the headset pose each frame was rendered with, and the one-eye video
        # reads one eye's mirror: SteamVR only.
        if style!='sbs': raise RuntimeError('The showcase or one-eye video needs SteamVR; the OpenXR Simulator records side by side only')
        if args.eye_width > 1280: raise RuntimeError('The OpenXR Simulator records up to 1280 px per eye; 1536 and 2048 need SteamVR')
        if runtime.get('video_stream_version') != 1:
            raise RuntimeError('This simulator needs the recording update; no runtime was changed')
        exe=Path(getattr(args,'simulator_recorder',ROOT/'dev-tools/wuwa-simulator-recorder.exe')).resolve()
        if not exe.is_file(): raise ValueError('wuwa-simulator-recorder.exe is missing')
        prefix=[str(exe)]; source='simulator'
    else:
        exe=args.recorder.resolve(); openvr=args.openvr.resolve()
        if not exe.is_file(): raise ValueError('wuwa-recorder.exe is missing')
        if not openvr.is_file(): raise ValueError('openvr_api.dll is missing')
        # --pitch: where the showcase view looks, in degrees (negative below the head); absent, the recorder's default.
        pitch=getattr(args,'pitch',None)
        if pitch is not None and (type(pitch) is not int or not -40<=pitch<=20): raise ValueError('Choose a showcase pitch of -40..20 degrees')
        flags=(['--showcase']+([f'--pitch={pitch}'] if pitch is not None else [])) if style=='showcase' else []
        # --eye: that eye's whole view (the side-by-side field of view) as one picture, not steadied.
        if style in ('left_eye','right_eye'): flags=['--eye='+style.split('_')[0]]
        # --sound: what the PC plays (the headset's output while SteamVR runs) as an AAC track.
        if getattr(args,'sound',False): flags.append('--sound')
        # --microphone: a microphone mixed into that track, and alone as microphone.wav ('default' or a Windows ID).
        microphone=getattr(args,'microphone','') or ''
        if microphone:
            volume=getattr(args,'mic_volume',100)
            if not MICROPHONE.fullmatch(microphone): raise ValueError('Choose a microphone from the list')
            if type(volume) is not int or not 0<=volume<=300: raise ValueError('Choose a microphone volume of 0..300 percent')
            flags+=['--microphone='+microphone,f'--mic-volume={volume}']
        # --sound-files: each source also alone beside the video (game.wav, microphone.wav), raw, for edits.
        if getattr(args,'sound_files',False) and (getattr(args,'sound',False) or microphone): flags.append('--sound-files')
        # --min-game-fps / --slow-seconds (1.2.7): end the part when the game's own frame rate, averaged over that many
        # seconds of the time it holds the scene, stays under that (end_reason slow_game). 0: off.
        slow=getattr(args,'min_game_fps',0) or 0
        if slow:
            seconds=getattr(args,'slow_seconds',20)
            if type(slow) is not int or not 1<=slow<=60: raise ValueError('Choose 1..60 fps for the slow-game stop')
            if type(seconds) is not int or not 5<=seconds<=300: raise ValueError('Choose 5..300 seconds for the slow-game stop')
            flags+=[f'--min-game-fps={slow}',f'--slow-seconds={seconds}']
        prefix=[str(exe)]+flags+[str(openvr)]; source='steamvr'
    return source, prefix+[str(client.pid),str(args.output.resolve()),str(min(args.seconds,300) if source=='simulator' else args.seconds),
        str(args.fps),str(args.eye_width),str(args.stop_file.resolve())]


def record(args):
    if type(args.seconds) is not int or not 1<=args.seconds<=LONGEST_PART: raise ValueError(f'Choose 1..{LONGEST_PART} seconds')
    if getattr(args,'input_plan',None) is not None and args.seconds>300: raise ValueError('An input plan records 1..300 seconds')
    if type(args.fps) is not int or args.fps not in (30,45,60): raise ValueError('Choose 30, 45 or 60 fps')
    if type(args.eye_width) is not int or args.eye_width not in EYE_WIDTHS: raise ValueError('Choose 720, 1024, 1280, 1536 or 2048 pixels per eye')
    if args.output.exists(): raise ValueError("Output already exists; preserve it and choose a new folder")
    sequence_module = plan = None
    if getattr(args, 'input_plan', None) is not None:
        if args.pid is None: raise ValueError('Input plans require an explicit --pid')
        if args.stop_file.exists(): raise ValueError('Stop file already exists; no input was requested')
        sequence_spec = importlib.util.spec_from_file_location('wuwa_input_sequence', Path(__file__).with_name('wuwa_input_sequence.py'))
        sequence_module = importlib.util.module_from_spec(sequence_spec)
        sequence_spec.loader.exec_module(sequence_module)
        plan = sequence_module.load_plan(args.input_plan, getattr(args, 'user_index', None), args.seconds, args.video_only)
    elif getattr(args, 'user_index', None) is not None:
        raise ValueError('--user-index requires --input-plan')
    client=live.LiveTest(profile=args.profile or live.PROFILE)
    if args.pid is not None and args.pid!=client.pid: raise ValueError("Game process changed")
    before=client.assert_live()
    if plan:
        sequence_module.check_backend(before, plan)
        client.require_foreground = True
        client.assert_focus()
    # Native helpers also bind to the live process. SteamVR refuses an absent
    # server or a different scene process; the simulator requires its own lease.
    motion=None
    with client.exclusive():
        source, command=recorder_command(args,client)
        purpose = 'content' if args.video_only else 'playtest'
        input_context = plan['context'] if plan else None
        before={**before,'recording_source':source,'recording_purpose':purpose,'input_context':input_context}
        if not args.video_only:
            if before.get("motion_recording",{}).get("active"): raise ValueError("A motion recording is already active")
            motion=Motion(client,args.output,min(args.seconds,300) if source=='simulator' else args.seconds,getattr(args,'style','sbs')=='sbs')
        error=None
        try:
            if plan:
                sequence_module.capture(client,args,command,plan)
            else:
                completed=subprocess.run(command,capture_output=True,text=True,
                    creationflags=getattr(subprocess,"CREATE_NO_WINDOW",0),timeout=args.seconds+45)
                if completed.returncode: raise RuntimeError(completed.stderr.strip() or "Video recording failed")
        except (OSError,RuntimeError,subprocess.TimeoutExpired) as exc: error=str(exc)
        finally:
            pieces=motion.finish() if motion else None
            if args.output.is_dir():
                (args.output/"before.json").write_text(json.dumps(before,indent=2),encoding="utf-8")
                metadata_path = args.output/'recording.json'
                if metadata_path.is_file():
                    metadata = json.loads(metadata_path.read_text(encoding='utf-8'))
                    metadata.update(purpose=purpose, input_context=input_context)
                    save_json(metadata_path,metadata)
                if getattr(args,'style','sbs')!='sbs':
                    # The replay page reads a side-by-side video; a showcase or one-eye recording is the video itself.
                    report={'style':args.style,'video':VIDEO[args.style],'motion_sidecar':(args.output/'motion.jsonl').is_file(),
                            'purpose':purpose,'input_context':input_context}
                else:
                    report=pieces or make_replay(args.output)
                    if pieces: report.update(purpose=purpose,input_context=input_context)
                report["error"]=error
                save_json(args.output/"replay.json",report)
        if error: raise RuntimeError(error)
    style=getattr(args,'style','sbs')
    return args.output/(VIDEO[style] if style!='sbs' else 'replay.html')


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("output",type=Path)
    p.add_argument("--seconds",type=int,choices=range(1,LONGEST_PART+1),metavar=f"1..{LONGEST_PART}",default=120)
    p.add_argument("--fps",type=int,choices=(30,45,60),default=30)
    p.add_argument("--eye-width",type=int,choices=EYE_WIDTHS,default=1024)
    p.add_argument("--sound",action="store_true",help="SteamVR: record what the PC plays (game, voice chat, notifications) as an AAC track")
    p.add_argument("--microphone",default='',help="SteamVR: also record a microphone ('default' or an ID from wuwa-recorder.exe --list-microphones), mixed in and alone as microphone.wav")
    p.add_argument("--mic-volume",type=int,choices=range(0,301),metavar="0..300",default=100,help="the microphone's level in percent")
    p.add_argument("--min-game-fps",type=int,default=0,help="SteamVR: end the recording when the game averages under this many fps (0: never)")
    p.add_argument("--slow-seconds",type=int,default=20,help="SteamVR: over this many seconds of the time it holds the scene (with --min-game-fps)")
    p.add_argument("--sound-files",action="store_true",help="SteamVR: also save each sound source alone, raw (game.wav, microphone.wav)")
    p.add_argument("--source",choices=('auto','steamvr','simulator'),default='auto')
    p.add_argument("--style",choices=STYLES,default='sbs',
                   help="showcase: the left eye as a steadied 16:9 video; left_eye / right_eye: that eye's whole view, "
                        "not steadied (SteamVR only) instead of both eyes side by side")
    p.add_argument("--pid",type=int)
    p.add_argument("--profile",type=Path)
    p.add_argument("--stop-file",type=Path)
    p.add_argument("--pitch",type=int,help="showcase: where the view looks, -40..20 degrees (negative below the head; default -12)")
    p.add_argument("--recorder",type=Path,default=ROOT/"dev-tools/wuwa-recorder.exe")
    p.add_argument("--simulator-recorder",type=Path,default=ROOT/"dev-tools/wuwa-simulator-recorder.exe")
    p.add_argument("--openvr",type=Path,default=ROOT/"dev-tools/openvr_api.dll")
    p.add_argument("--video-only",action="store_true",help="Clean video only for an older backend; no camera telemetry claim")
    p.add_argument('--input-plan',type=Path,help='Developer-only: bounded controller plan JSON with gameplay or game-menu context; requires live-control handover')
    p.add_argument('--user-index',type=int,choices=range(4),help='Connected physical Xbox slot for --input-plan; never inferred')
    p.add_argument("--rebuild-replay",action="store_true",help="Read existing video/sidecars without connecting to the game")
    args=p.parse_args(argv)
    if args.stop_file is None: args.stop_file=args.output.with_suffix('.stop')
    if args.rebuild_replay:
        if args.input_plan is not None or args.user_index is not None: raise ValueError('Replay rebuilding cannot request input')
        print(json.dumps(make_replay(args.output))); return 0
    print(record(args))
    return 0


if __name__=="__main__":
    try: sys.exit(main())
    except (OSError,RuntimeError,ValueError) as error: print(f"Recording stopped: {error}",file=sys.stderr); sys.exit(1)
