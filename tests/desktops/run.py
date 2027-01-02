#!/usr/bin/env python3
"""Checks LibreCodec on the Windows that people have at home.

GitHub only offers Windows Server. This runs on one of its Linux computers, which can start virtual machines: it installs
the evaluation edition of Windows 10 or 11 from Microsoft without any questions, signs in, and does there what the steps
say. Everything is gone together with the computer. It is not meant for a computer you work with.
"""

import argparse
import contextlib
import hashlib
import http.server
import json
import os
import pathlib
import queue
import shutil
import socket
import subprocess
import sys
import threading
import time
import traceback
import urllib.parse

import scenario

HERE = pathlib.Path(__file__).resolve().parent
WORK = pathlib.Path(os.environ.get("DESKTOP_WORK", "/mnt/desktop"))
SHARE = WORK / "share"
RESULTS = WORK / "results"
PORT = 8000

CDN = "https://software-static.download.prss.microsoft.com/dbazure/"
SYSTEMS = {
    # The checksum of Windows 10 is the one that Microsoft has published for it.
    "win10": (
        CDN + "988969d5-f34g-4e03-ac9d-1f9786c66750/19045.2006.220908-0225.22h2_release_svc_refresh_"
        "CLIENTENTERPRISEEVAL_OEMRET_x64FRE_en-us.iso",
        "ef7312733a9f5d7d51cfa04ac497671995674ca5e1058d5164d6028f0938d668",
    ),
    "win11": (
        CDN + "888969d5-f34g-4e03-ac9d-1f9786c66749/26200.6584.250915-1905.25h2_ge_release_svc_refresh_"
        "CLIENTENTERPRISEEVAL_OEMRET_x64FRE_en-us.iso",
        "a61adeab895ef5a4db436e0a7011c92a2ff17bb0357f58b13bbc4062e535e7b9",
    ),
}


def say(*words):
    print(time.strftime("%H:%M:%S"), *words, flush=True)


class Job:
    """A script for one of the two agents in Windows."""

    def __init__(self, number, role, script, bits, timeout):
        self.number = number
        self.role = role
        self.script = script
        self.bits = bits
        self.timeout = timeout
        self.output = bytearray()
        self.code = None
        self.finished = threading.Event()


class Machine:
    def __init__(self, system):
        self.system = system
        self.queues = {"admin": queue.Queue(), "user": queue.Queue()}
        self.jobs = {}
        self.seen = {}  # when an agent last asked for work, and since when its Windows has been running
        self.monitor = None
        self.reader = None
        self.lock = threading.Lock()
        self.process = None
        self.wave = None

    # --- The virtual computer

    def start(self):
        address, checksum = SYSTEMS[self.system]
        image = WORK / f"{self.system}.iso"
        say("Downloading", address.rsplit("/", 1)[1])
        subprocess.run(["curl", "-fsSL", "--retry", "5", "-o", image, address], check=True)
        with image.open("rb") as file:
            found = hashlib.file_digest(file, "sha256").hexdigest()
        if found != checksum:
            raise RuntimeError(f"The checksum is {found} instead of {checksum}")
        answers = WORK / "answers"
        shutil.rmtree(answers, ignore_errors=True)
        answers.mkdir()
        for name in ("autounattend.xml", "prepare.ps1", "agent.ps1", "choices.ps1"):
            shutil.copy(HERE / name, answers / name)
        subprocess.run(["genisoimage", "-quiet", "-J", "-r", "-V", "ANSWERS", "-o", WORK / "answers.iso", answers], check=True)
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", WORK / "disk.qcow2", "90G"], check=True)
        shutil.copy("/usr/share/OVMF/OVMF_VARS_4M.fd", WORK / "variables.fd")

        clock = "hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_vpindex,hv_runtime,hv_synic,hv_time,hv_stimer,hv_frequencies"
        command = [
            "qemu-system-x86_64", "-name", self.system, "-machine", "q35,accel=kvm", "-cpu", "host," + clock,
            "-smp", "4,sockets=1,cores=4,threads=1", "-m", os.environ.get("DESKTOP_MEMORY", "10240"),
            "-drive", "if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,unit=1,file={WORK / 'variables.fd'}",
            "-drive", f"id=disk,if=none,format=qcow2,cache=unsafe,discard=unmap,file={WORK / 'disk.qcow2'}",
            "-device", "nvme,drive=disk,serial=desktop,bootindex=1",
            "-drive", f"id=windows,if=none,media=cdrom,readonly=on,file={image}",
            "-device", "ide-cd,drive=windows,bus=ide.0,bootindex=2",
            "-drive", f"id=answers,if=none,media=cdrom,readonly=on,file={WORK / 'answers.iso'}",
            "-device", "ide-cd,drive=answers,bus=ide.1",
            "-device", "VGA,vgamem_mb=64", "-device", "qemu-xhci", "-device", "usb-tablet",
            "-nic", "user,model=e1000e", "-rtc", "base=localtime", "-display", "none",
            "-qmp", f"unix:{WORK / 'monitor'},server=on,wait=off",
        ]
        if self.wave:
            command.extend(["-audiodev", f"wav,id=output,path={self.wave},out.frequency=48000,out.channels=2,out.format=s16"])
        self.process = subprocess.Popen(command, stdout=(WORK / "qemu.log").open("w"), stderr=subprocess.STDOUT)
        for _ in range(60):
            time.sleep(0.5)
            if self.process.poll() is not None:
                raise RuntimeError("QEMU has stopped: " + (WORK / "qemu.log").read_text())
            try:
                self.monitor = socket.socket(socket.AF_UNIX)
                self.monitor.connect(str(WORK / "monitor"))
                break
            except OSError:
                continue
        self.reader = self.monitor.makefile("r")
        self.reader.readline()
        self.ask("qmp_capabilities")
        # The disk is empty, so the firmware goes on to the disc, which wants a key. Not Return: Windows Setup may be
        # there already, with a button to cancel it.
        for _ in range(45):
            self.press("a")
            time.sleep(0.5)

    def ask(self, command, **arguments):
        with self.lock:
            self.monitor.sendall(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
            while True:
                answer = json.loads(self.reader.readline())
                if "error" in answer:
                    raise RuntimeError(f"{command}: {answer['error']}")
                if "return" in answer:
                    return answer["return"]

    def press(self, *keys):
        """Presses keys together, like press("ctrl", "a")."""
        self.ask("send-key", keys=[{"type": "qcode", "data": key} for key in keys])

    def write(self, text):
        names = {" ": "spc", ".": "dot", "-": "minus", "/": "slash", "\\": "backslash", ",": "comma", "=": "equal"}
        for letter in text:
            key = names.get(letter, letter.lower())
            self.press(*(["shift", key] if letter.isupper() else [key]))
            time.sleep(0.2)

    def point(self, x, y, width=1280, height=800):
        self.ask("input-send-event", events=[
            {"type": "abs", "data": {"axis": "x", "value": int(x * 32767 / width)}},
            {"type": "abs", "data": {"axis": "y", "value": int(y * 32767 / height)}}])

    def click(self, x, y, button="left", times=1):
        self.point(x, y)
        time.sleep(0.15)
        for _ in range(times):
            for down in (True, False):
                self.ask("input-send-event", events=[{"type": "btn", "data": {"button": button, "down": down}}])
                time.sleep(0.04)

    def photograph(self, name):
        target = RESULTS / f"{name}.png"
        target.parent.mkdir(parents=True, exist_ok=True)
        self.ask("screendump", filename=str(target), format="png")
        return target

    # --- The agents in Windows

    def begin(self, role, script, bits=64, timeout=420):
        job = Job(len(self.jobs) + 1, role, (HERE / "common.ps1").read_text("utf-8") + "\n" + script, bits, timeout)
        self.jobs[job.number] = job
        self.queues[role].put(job)
        return job

    def run(self, role, script, limit=900, bits=64):
        """Returns the exit code and what the script has written."""
        job = self.begin(role, script, bits, limit)
        if not job.finished.wait(limit):
            return None, job.output.decode("utf-8", "replace") + f"\n[no end after {limit} s]"
        return job.code, job.output.decode("utf-8", "replace")

    def wait_for_agents(self, limit, after=0.0):
        """Waits until both agents ask for work, in a Windows that has started later than a given time."""
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if self.process.poll() is not None:
                raise RuntimeError("QEMU has stopped: " + (WORK / "qemu.log").read_text())
            if all(role in self.seen and self.seen[role][1] > after for role in self.queues):
                return True
            time.sleep(1)
        return False

    def restart(self, limit=600):
        before = max((since for _, since in self.seen.values()), default=0.0)
        self.begin("admin", "shutdown.exe /r /t 1")
        return self.wait_for_agents(limit, before + 1)

    def answer(self, job):
        return json.dumps({"id": job.number, "bits": job.bits, "script": job.script, "limit": job.timeout}).encode()


def make_handler(machine):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *arguments):
            pass

        def reply(self, status, body=b""):
            self.send_response(status)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def body(self):
            return self.rfile.read(int(self.headers.get("Content-Length", "0")))

        def do_GET(self):
            place = urllib.parse.urlsplit(self.path)
            values = dict(urllib.parse.parse_qsl(place.query))
            if place.path == "/next":
                role = values["role"]
                machine.seen[role] = (time.monotonic(), float(values.get("since", "0").replace(",", ".")))
                try:
                    self.reply(200, machine.answer(machine.queues[role].get(timeout=10)))
                except queue.Empty:
                    self.reply(200)
                return
            file = (SHARE / urllib.parse.unquote(place.path).lstrip("/")).resolve()
            if not file.is_relative_to(SHARE.resolve()) or not file.is_file():
                self.reply(404)
                return
            self.send_response(200)
            self.send_header("Content-Length", str(file.stat().st_size))
            self.end_headers()
            with file.open("rb") as source:
                shutil.copyfileobj(source, self.wfile, 1024 * 1024)

        def do_POST(self):
            place = urllib.parse.urlsplit(self.path)
            values = dict(urllib.parse.parse_qsl(place.query))
            data = self.body()
            if place.path == "/result":
                target = (RESULTS / values["name"]).resolve()
                if not target.is_relative_to(RESULTS.resolve()):
                    self.reply(400)
                    return
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
            else:
                job = machine.jobs[int(values["id"])]
                job.output += data
                if place.path == "/done":
                    job.code = int(values["code"])
                    job.finished.set()
            self.reply(200)

        do_PUT = do_POST

    return Handler


class Run:
    """One fresh desktop, a named scenario and a record of every assertion, including failures."""

    def __init__(self, machine, case):
        self.machine = machine
        self.system = machine.system
        self.case = case
        self.here = HERE
        self.share = SHARE
        self.results = RESULTS
        self.state = {}
        self.steps = []
        self.name = ""
        self.report = {"os": self.system, "case": case, "steps": self.steps, "complete": False}

    def save(self):
        (self.results / "checks.json").write_text(json.dumps(self.report, indent=2), encoding="utf-8")

    def check(self, passed, message):
        self.steps[-1]["checks"].append({"ok": bool(passed), "message": message})
        print("  OK" if passed else "  FAILED", message)

    def perform(self, function):
        self.name = function.__name__
        stage = {"name": self.name, "checks": []}
        self.steps.append(stage)
        say("Starting", self.name)
        start = time.monotonic()
        log = self.results / f"{len(self.steps):02}-{self.name}.txt"
        with log.open("w", encoding="utf-8") as stream, contextlib.redirect_stdout(stream):
            try:
                function(self)
            except Exception as problem:
                self.check(False, f"{type(problem).__name__}: {str(problem)[:1000]}")
                traceback.print_exc(file=stream)
                stage["exception"] = True
            if self.machine.monitor is not None:
                try:
                    self.machine.photograph(f"{self.name}/end")
                except Exception as problem:
                    print("No photograph:", problem)
        stage["seconds"] = round(time.monotonic() - start, 1)
        stage["passed"] = all(check["ok"] for check in stage["checks"])
        self.save()
        print(log.read_text("utf-8").strip(), flush=True)
        say(self.name, "passed" if stage["passed"] else "failed", "after", stage["seconds"], "s")
        return not stage.get("exception", False)


def boot(run):
    machine = run.machine
    machine.start()
    say("Installing Windows")
    end = time.monotonic() + 3600
    retry_at = time.monotonic() + 20 * 60
    last_boot = None
    while time.monotonic() < end:
        ready = machine.wait_for_agents(90)
        machine.photograph("boot/latest")
        if ready:
            output = {"audiodev": "output"} if machine.wave else {}
            machine.ask("device_add", driver="usb-audio", id="sound", **output)
            time.sleep(12)
            return
        # Before any test runs, the firmware can occasionally stop at the logo. Only retry a stalled boot once,
        # never reboot a trial in which either agent has started or the installer is visibly progressing.
        frame = (RESULTS / "boot" / "latest.png").read_bytes()
        if not machine.seen and time.monotonic() > retry_at and frame == last_boot:
            say("No agents and unchanged boot screen, retrying firmware boot once")
            machine.photograph("boot/stalled")
            machine.ask("system_reset")
            retry_at = end
            for _ in range(45):
                machine.press("a")
                time.sleep(0.5)
        last_boot = frame
    raise TimeoutError("Windows installation did not finish")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("system", choices=SYSTEMS)
    parser.add_argument("case", choices=("a", "b"), help="a: upgrade 0.15.0, b: install 0.16.0 first")
    options = parser.parse_args()
    for folder in (SHARE, RESULTS):
        folder.mkdir(parents=True, exist_ok=True)
    machine = Machine(options.system)
    run = Run(machine, options.case)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), make_handler(machine))
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        steps = [function for cases, function in scenario.STEPS if run.case in cases]
        if run.case == "a":
            machine.wave = WORK / "test-output.wav"
        if os.environ.get("DESKTOP_SERIES") == "control":
            if (run.system, run.case) != ("win11", "a"):
                raise ValueError("The additional control is only for the Windows 11 upgrade")
            run.report["series"] = "control"
            steps = steps[:steps.index(scenario.opus) + 1]
            steps.extend([scenario.repeat_sounds, scenario.removal, scenario.after_removal])
        if os.environ.get("DESKTOP_SERIES") == "clock":
            if (run.system, run.case) != ("win11", "a"):
                raise ValueError("This paired observation is for Windows 11 A")
            run.report["series"] = "clock"
            steps = steps[:steps.index(scenario.sounds) + 1]
            steps.extend([scenario.clock_candidate, scenario.removal, scenario.clock_native])
        for function in steps:
            if function is scenario.system and not run.perform(boot):
                return 1
            finished = run.perform(function)
            # Other observations are still useful after a failed assertion. Do not run on an unprepared desktop.
            if not finished and function in (scenario.share, scenario.system, scenario.package):
                return 1
            if machine.process and machine.process.poll() is not None:
                return 1
        run.report["complete"] = True
        run.save()
        failed = [stage["name"] for stage in run.steps if not stage["passed"]]
        say("Failed steps:", failed or "none")
        return int(bool(failed))
    finally:
        if machine.process:
            machine.process.kill()
            machine.process.wait()
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    sys.exit(main())
