"""Controller-driven, two-boot PAL Dolphin recorder preference and RAM restore check."""
import argparse
import hashlib
import io
import json
import math
from pathlib import Path
import re
import shutil
import statistics
import struct
import sys
import time
from timewarp_state_measure import ROOT
from timewarp_dolphin_msgt_runtime import RecordingRuntime, prepare, A, B, Y, START


def verify_continuation(trace, flags, parent, child, name):
    sys.path.insert(0, str(ROOT / 'tools/ghost_trace'))
    from inspect_trace import chunk_payload, checksum

    header = struct.unpack_from('>16I', trace)
    assert header[5] == child and checksum(trace[:60]) == header[15]
    assert (flags & 0x23) == (header[9] & 0x23) == 0x23
    stream = io.BytesIO(trace)
    stream.seek(64)
    before = after = marker = chunks = 0
    poses = [0, 0]
    inputs = [0, 0]
    while stream.tell() < len(trace) - 32:
        words = struct.unpack('>8I', stream.read(32))
        body = chunk_payload(stream, words, header[1], len(trace) - 32)
        assert words[0] == child and words[1] == chunks + 1 and (checksum(body) == words[3])
        chunks += 1
        at = 0
        while at < len(body):
            kind, length, frame, _ = struct.unpack_from('>HHII', body, at)
            at += 12
            assert at + length <= len(body)
            if kind == 27:
                assert length == 48
                schema, assisted, _, nonce, parent_id, fence = struct.unpack_from('>6I', body, at)
                assert (schema, assisted, nonce, parent_id) == (1, 0x23, header[4], parent) and fence
                marker = frame
            elif kind == 2:
                if marker and frame > marker:
                    after += 1
                elif not marker:
                    before += 1
            if kind == 3:  # Per-tick Mario state.
                poses[int(bool(marker))] += 1
            elif kind in (14, 20):  # Full and delta controller records.
                inputs[int(bool(marker))] += 1
            at += length
    done = struct.unpack('>8I', stream.read(32))
    assert stream.read() == b'' and done[:4] == (0x444F4E45, child, chunks, len(trace) - 32)
    assert marker and before and after, ('missing playable data around restore', marker, before, after)
    assert all(poses) and all(inputs), ("missing Mario poses or inputs around restore", poses, inputs)
    return {
        'file': name, 'parent_run': parent, 'child_run': child, 'marker_frame': marker,
        'frames_before': before, 'frames_after': after, 'poses': poses, 'inputs': inputs,
        'bytes': len(trace), 'chunks': chunks, 'flags': flags, 'sha256': hashlib.sha256(trace).hexdigest(),
    }


class SwitchRuntime(RecordingRuntime):

    def preference(self):
        ids = re.findall('\\bX\\((SETTING_[A-Z_0-9]+),', (ROOT / 'include/susamune/settings_list.h').read_text())
        bank = self.u32(self.symbols['gSettings']) + ids.index('SETTING_FAVORITES_EXTRA_9')
        return (self.read(bank, 1)[0] & 1) == 0

    def recording(self):
        return bool(self.call('recording__10GhostTrace'))

    def row(self, number):
        tab = self.open_ghosts()
        for _ in range(100):
            now = self.u32(tab + 4)
            if now == number:
                return tab
            self.feed(cy=-90 if number > now else 90)
        raise RuntimeError(('could not reach Ghosts row', number, self.u32(tab + 4)))

    def toggle(self, on):
        assert self.preference() != on
        tab = self.row(0)
        self.feed(A)
        self.feed(cy=-90)
        assert self.u32(tab + 4) == 1, 'Ghost options did not select its recording row'
        self.feed(A)
        assert self.preference() == on, 'A did not toggle the recording preference'
        self.feed(B)
        self.feed(Y | START)
        assert not self.menu()['shown']

    def quiet(self):
        self.hold_polls(12)
        for _ in range(3):
            assert not self.recording() and (not self.call('capturing__14GhostRecording')), self.state()
            self.hold_polls(4)

    def exit_area(self):

        def menu():
            director = self.u32(self.symbols['gpMarDirector'])
            return director and self.state()['state'] == 5 and self.u32(director + 172)
        self.wait('normal gameplay after menu or Watch', lambda: self.state()['state'] == 4, 25)
        self.hold_polls(24)
        for _ in range(3):
            self.feed(START)
            self.hold_polls(5)
            if menu():
                break
        pause = self.wait('retail pause menu', menu, 8)
        self.wait('retail pause options ready', lambda: self.u32(pause + 16) == 1, 12)
        selected = lambda: self.read(pause + 228, 1)[0]
        for controls in ({'buttons': 4}, {'buttons': 4}, {'y': -90}, {'y': -90}, {'cy': -90}, {'buttons': 8}, {'y': 90}):
            if selected() == 2:
                break
            self.feed(**controls)
        assert selected() == 2, ('Exit Area not highlighted', selected())
        self.feed(A)
        self.wait('ordinary game entry into Delfino Plaza', lambda: self.state()['scene'] >> 8 == 1 and self.state()['state'] == 4, 35)

    def watch_pair(self):
        assert self.call('totalCount__12GhostStorage', 0) == 2
        tab = self.row(10)
        self.feed(A)
        self.feed(1024)
        self.feed(cy=-90)
        assert self.u32(tab + 4) == 11
        self.feed(A)
        self.wait('Watch 2 displays with recording switched off', lambda: self.call('displaying__21GhostComparisonNative'), 50)
        self.wait('both saved ghost models submit', lambda: self.read(self.symbols['sSubmitted__Q210GhostModel0'], 2) == b'\x01\x01', 35)
        self.feed(B | START)
        self.wait('Watch 2 stopped', lambda: not self.call('displaying__21GhostComparisonNative'), 15)

    def race_saved(self):
        self.row(10)
        self.feed(A)
        self.feed(A)
        scratch = self.info['pad_stub'] + 2624

        def target():
            if not self.call('playbackInfo__5Ghost', scratch):
                return None
            fields = struct.unpack('>5IBBBBI', self.read(scratch, 28))
            return {'poses': fields[0], 'scene': fields[5] << 8 | fields[6]} if fields[0] and fields[8] else None
        selected = self.wait('saved race target pinned', target, 40)
        if self.menu()['shown']:
            self.feed(Y | START)
        assert selected['scene'] == 0x0200 and (not self.preference())
        self.reset_course(False)
        self.wait('saved race ghost model submitted', lambda: self.read(self.symbols['sSubmitted__Q210GhostModel0'], 1) == b'\x01', 30)
        self.quiet()
        return selected

    def export_continued(self, card):
        old_files = set(card.glob('*/*ms_p0_*.gci'))
        parent = self.call('ownedRun__10GhostTrace')
        self.exercise_ram_load()
        child = self.call('ownedRun__10GhostTrace')
        assert parent and child and (parent != child), ('load did not adopt a new run', parent, child)
        tab = self.row(9)
        self.feed(A)
        assert self.read(tab + 10, 1)[0], 'Save latest confirmation missing'
        self.feed(A)

        def saved():
            for path in sorted(set(card.glob('*/*ms_p0_*.gci')) - old_files):
                try:
                    contents = path.read_bytes()
                except (FileNotFoundError, PermissionError):
                    continue
                if len(contents) < 320 or contents[64:68] != b'MSGM':
                    continue
                size = struct.unpack_from('>I', contents, 64 + 224)[0]
                trace = contents[320:320 + size]
                if len(trace) == size and trace[:4] == b'MSTR' and (trace[-32:-28] == b'DONE'):
                    return (trace, struct.unpack_from('>I', contents, 64 + 28)[0], path.name)
            return None
        trace, flags, name = self.wait('saved a completed post-restore ghost to the private card', saved, 50)
        return verify_continuation(trace, flags, parent, child, name)

    def position(self):
        return struct.unpack('>3f', self.read(self.u32(self.symbols['gpMarioOriginal']) + 16, 12))

    def pad(self, buttons=0, x=0):
        self.write(self.pad_address, struct.pack('>HbbbbBBBBbB', buttons, x, 0, 0, 0, 0, 0, 0, 0, 0, 0))

    def polls(self):
        return self.u32(self.callbox + 48)

    def hold_polls(self, count):
        target = self.polls() + count
        until = time.monotonic() + 10
        while self.polls() < target:
            self.alive(until)
            time.sleep(0.002)

    def save_state(self):
        at = self.position()
        scratch = self.info['pad_stub'] + 2624
        mgr = self.u32(self.symbols['gSavestateMgr'])
        for _ in range(5):
            self.feed(1)
            self.hold_polls(5)
            self.call('slotInfo__16SavestateManager', scratch, mgr, 0)
            detail = self.read(scratch, 12)
            if detail[0] and struct.unpack_from('>I', detail, 4)[0]:
                return (at, struct.unpack_from('>2I', detail, 4))
        raise RuntimeError('Slot one did not save')

    def reset_course(self, expect_recording):
        old = self.call('generation__17GhostStageContext')
        self.feed(B | 8)

        def ready():
            state = self.state()
            if state['scene'] == 0x0200 and state['stage_setup'] and (state['state'] == 4):
                return self.call('generation__17GhostStageContext') != old and self.recording() == expect_recording
            if state['state'] < 3:
                self.feed(START, duration=0.08)
            return False
        self.wait('Bianco reset with the requested recording preference', ready, 50)

    def measure(self, point):
        self.feed(x=-90, duration=0.5)
        self.hold_polls(4)
        assert math.dist(self.position(), point) > 24, (self.position(), point)
        was_recording = self.recording()
        previous_run = self.call('ownedRun__10GhostTrace')
        initial = self.polls()
        start = time.perf_counter()
        self.pad(2)
        stamp = frames = None
        release = False
        until = time.monotonic() + 20
        while True:
            self.alive(until)
            now = time.perf_counter()
            polls = self.polls()
            if not release and polls - initial >= 2:
                self.pad()
                release = True
            if max((abs(a - b) for a, b in zip(self.position(), point))) < 3:
                if stamp is None:
                    stamp = now - start
                    frames = polls - initial
                if not self.read(self.symbols['sBusy__0'], 1)[0]:
                    self.pad()
                    while self.polls() <= polls:
                        self.alive(until)
                        time.sleep(0.001)
                    result = {
                        'tap_to_position_polls': frames,
                        'tap_to_input_polls': self.polls() - initial,
                        'tap_to_position_ms': round(stamp * 1000, 2),
                        'tap_to_input_ms': round((time.perf_counter() - start) * 1000, 2),
                    }
                    break
            time.sleep(0.001)
        result.update(capturing_before=was_recording, capturing_after=self.recording(),
                      run_before=previous_run, run_after=self.call('ownedRun__10GhostTrace'))
        self.hold_polls(4)
        print('RAM restore', result, flush=True)
        return result

def run(args):
    out = args.output.resolve()
    out.mkdir()
    card = out / 'card'
    seeds = []
    for region in ('EUR', 'USA'):
        dst = card / region
        dst.mkdir(parents=True)
        for src in sorted((args.seed_card / region).glob('*ms_p0_*.gci')):
            shutil.copyfile(src, dst / src.name)
            seeds.append((region, src.name))
    assert len(list((card / 'EUR').glob('*.gci'))) == 2
    report = {'seed_files': seeds, 'boot': []}
    game = None

    def settings_files():
        return {str(p.relative_to(card)): hashlib.sha256(p.read_bytes()).hexdigest() for p in card.glob('*/*susamune_settings*.gci')}
    try:
        info, native, base, _ = prepare(args, out)
        info['keep_test_iso'] = True
        report['build'] = info['production_build']
        for phase in range(2):
            game = SwitchRuntime(args.dolphin, out, info, native, base, card)
            with game:
                for ext in json.loads((args.build / 'pinned-link/pal/receipt.json').read_text())['cold_extensions']:
                    game.symbols[ext['name']] = ext['cold_address']
                game.select_stage(0x0f00)
                game.wait('native backend available', lambda: game.call('enabled__14GhostRecording'))
                game.select_stage(0x0200)
                game.wait('private library scanned', lambda: game.call('catalogReady__12GhostStorage'))
                print('Boot', phase + 1, 'preference', game.preference(), 'card', game.call('totalCount__12GhostStorage', 0), flush=True)
                assert game.preference() == (phase == 0)
                if phase:
                    game.quiet()
                    game.watch_pair()
                    assert not game.preference()
                    report['raced_while_off'] = game.race_saved()
                    game.toggle(True)
                    game.exit_area()
                    game.wait('ordinary Plaza entry starts a fresh recording', game.recording)
                    report['ordinary_entry_after_reenable'] = game.state()
                    report['ordinary_run_after_reenable'] = game.call('ownedRun__10GhostTrace')
                    game.select_stage(0x0302)
                    game.wait('fresh IL captures after switching on', game.recording)
                    report['fresh_run_after_reenable'] = game.call('ownedRun__10GhostTrace')
                    assert report['fresh_run_after_reenable']
                    report['saved_continuation'] = game.export_continued(card)
                else:
                    game.wait('default on captures a real stage', game.recording)
                    game.feed(x=90, duration=0.55)
                    game.hold_polls(10)
                    point, info_slot = game.save_state()
                    report['saved_state'] = {'position': point, 'generation': info_slot[0], 'bytes': info_slot[1]}
                    game.reset_course(True)
                    report['on'] = [game.measure(point) for _ in range(4)]
                    if not game.recording():
                        game.select_stage(0x0302)
                        game.select_stage(0x0200)
                    game.wait('active ghost before turning off', game.recording)
                    saved_preferences = settings_files()
                    game.toggle(False)
                    game.quiet()
                    game.reset_course(False)
                    report['off_same_slot'] = [game.measure(point) for _ in range(4)]
                    game.quiet()
                    game.exit_area()
                    game.quiet()
                    report['ordinary_entry_off'] = game.state()
                    game.select_stage(0x0302)
                    game.quiet()
                    report['il_entry_off'] = game.state()
                    game.wait('private card saved the changed settings', lambda: settings_files() and settings_files() != saved_preferences, 40)
                    report['closed_settings_files'] = settings_files()
            report['boot'].append(game.evidence)
            assert game.evidence['owned_process_stopped']
        report['passed'] = True
    except BaseException as exc:
        report['error'] = repr(exc)
        raise
    finally:
        if game and game.evidence not in report['boot']:
            report['boot'].append(game.evidence)
        iso = out / 'input.iso'
        if iso.is_file() and iso.resolve().parent == out and (game is None or game.evidence.get('owned_process_stopped')):
            iso.unlink()
        for k in ('on', 'off_same_slot'):
            if k in report:
                metrics = ('tap_to_position_polls', 'tap_to_input_polls',
                           'tap_to_position_ms', 'tap_to_input_ms')
                report[k + '_median'] = {
                    metric: statistics.median(item[metric] for item in report[k])
                    for metric in metrics
                }
        report['iso_cleaned'] = not iso.exists()
        (out / 'receipt.json').write_text(json.dumps(report, indent=2))
        print('Receipt', out / 'receipt.json', report.get('passed', False), report.get('error', ''), flush=True)
if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('build', 'iso', 'dolphin'):
        ap.add_argument('--' + name, required=True, type=Path)
    ap.add_argument('--output', required=True, type=Path, help='New private test directory')
    ap.add_argument('--seed-card', required=True, type=Path,
                    help='GCI-folder card containing two PAL Bianco 1 personal ghosts')
    run(ap.parse_args())
