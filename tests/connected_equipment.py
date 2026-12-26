# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Check connected CTest and Qt results and retain only synthetic journey progress."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import threading
import xml.etree.ElementTree as ET

QT = "aimora.julia-drafting.quickInsertEquipment"
ROWS = ("blank", "pump-station")
SERVICE = {"aimora.julia-equipment." + part for part in (
    "transformer_inputs", "winding_metadata", "industrial_equipment", "industrial_placement",
    "balanced_feeder", "cable_draft", "load_draft", "terminal_feeder",
)}
CTEST = ["ctest", "--test-dir", "build", "-C", "Release", "--no-tests=error"]


def verify(file, names):
    tests = ET.parse(file).findall("testcase")
    if sorted(test.get("name") for test in tests) != sorted(names):
        raise SystemExit("Execution does not match discovery")
    for test in tests:
        name = test.get("name")
        if test.get("status") != "run" or any(
            test.find(tag) is not None for tag in ("skipped", "failure", "error")
        ):
            raise SystemExit(f"Unsuccessful or skipped test {name}")
        output = test.findtext("system-out", "")
        if name != QT and ("Test Summary:" not in output or "Broken" in output):
            raise SystemExit(f"Missing or incomplete Julia result {name}")
        print(name, "passed")


def feeder(method, report):
    """Require one complete run in both Qt formats without logging project data."""
    names = ["initTestCase", method, "cleanupTestCase"]
    try:
        text = Path(report + ".txt").read_text(encoding="utf-8").splitlines()
        root = ET.parse(report + ".xml").getroot()
    except (OSError, UnicodeError, ET.ParseError):
        raise SystemExit("Unreadable or malformed feeder report") from None

    results = [line for line in text if re.match(r"^(PASS|FAIL|SKIP|XFAIL|XPASS|Totals:)", line)]
    if len(results) != 4 or not re.fullmatch(
        r"Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, [0-9]+ms", results[-1]
    ):
        raise SystemExit("Unexpected feeder test totals")
    for line, name in zip(results, names):
        if not re.fullmatch(r"PASS +: FeederIntegrationTests::" + re.escape(name) + r"\(\)", line):
            raise SystemExit(f"Missing Qt text pass for {name}")

    functions = root.findall("TestFunction")
    if (root.tag != "TestCase" or root.get("name") != "FeederIntegrationTests"
            or len(list(root.iter("TestCase"))) != 1
            or len(list(root.iter("TestFunction"))) != 3
            or [node.get("name") for node in functions] != names
            or len(list(root.iter("Incident"))) != 3):
        raise SystemExit("Unexpected feeder XML execution")
    for node in functions:
        if [item.get("type") for item in node.findall("Incident")] != ["pass"]:
            raise SystemExit(f"Missing Qt XML pass for {node.get('name')}")
    print(method, "verified in Qt text and XML")


def service():
    found = json.loads(subprocess.check_output(
        CTEST + ["-R", r"^aimora[.]julia-(equipment[.]|drafting[.]quickInsertEquipment$)",
                 "--show-only=json-v1"]
    ))
    names = sorted(test["name"] for test in found["tests"])
    if names != sorted(SERVICE | {QT}):
        raise SystemExit(f"Unexpected connected tests {names}")
    report = Path("equipment.xml").resolve()
    subprocess.run(CTEST + ["-R", "^aimora[.]julia-equipment[.]", "--output-on-failure",
                             "--test-output-size-passed", "1048576", "--output-junit", report],
                   check=True)
    verify(report, SERVICE)


def outcomes(row):
    """Emit only known result codes. Never upload XML with paths, messages or host data."""
    result = {"row": row}
    for key, file in (("ctest", Path(f"ctest-{row}.xml")),
                      ("qt", Path(f"build/equipment-journeys-{row}.xml"))):
        try:
            root = ET.parse(file).getroot()
        except FileNotFoundError:
            result[key] = "missing"
            continue
        except ET.ParseError:
            result[key] = "incomplete"
            continue
        result[key] = "unexpected"
        if key == "ctest":
            cases = root.findall("testcase")
            if len(cases) != 1 or cases[0].get("name") != QT:
                continue
            case = cases[0]
            for tag in ("error", "failure", "skipped"):
                if case.find(tag) is not None:
                    result[key] = tag
                    break
            else:
                if case.get("status") == "run":
                    result[key] = "pass"
        elif root.get("name") == "JuliaDraftingIntegrationTests":
            events = root.findall("./TestFunction[@name='quickInsertEquipment']/Incident")
            if len(events) == 1 and events[0].findtext("DataTag") == row:
                code = events[0].get("type")
                if code in ("pass", "fail", "skip", "xfail", "xpass", "fatal"):
                    result[key] = code
                    line = events[0].get("line", "")
                    if code != "pass" and re.fullmatch(r"[0-9]{1,6}", line):
                        result["qt_line"] = int(line)
    text = json.dumps(result, sort_keys=True)
    Path(f"outcomes-{row}.json").write_text(text + "\n", encoding="utf-8")
    print(text, flush=True)


def journey(row):
    # Reconfigure only the test selector. Each process owns one Qt application
    # and one Service. A completed row is uploaded before the next row starts.
    subprocess.run(["cmake", "-S", "AIMORAStudio", "-B", "build",
                    "-DAIMORA_NATIVE_EQUIPMENT_ROW=" + row], check=True)
    report = Path(f"ctest-{row}.xml").resolve()
    path = Path(f"progress-{row}.txt").resolve()
    path.write_text("", encoding="utf-8")
    with path.open("a", encoding="utf-8", buffering=1) as progress:
        def record(text):
            print(text, flush=True)
            print(text, file=progress)

        record("Starting " + row)
        command = CTEST + ["-R", "^" + re.escape(QT) + "$", "-V", "--output-junit", report]
        env = dict(os.environ, AIMORA_EQUIPMENT_PROGRESS="1", AIMORA_EQUIPMENT_PROGRESS_FILE=str(path))
        # Qt already flushes milestones to the file. A grandchild inheriting a
        # pipe must not keep the parent waiting for EOF after CTest has exited.
        done = threading.Event()

        def trace():
            with path.open(encoding="utf-8", errors="replace") as stream:
                while True:
                    end = done.is_set()
                    while True:
                        position = stream.tell()
                        line = stream.readline()
                        if not line.endswith("\n"):
                            stream.seek(position)
                            break
                        if re.fullmatch(r'Drawing (?:Service (?:state|response|exit) [-0-9 ]+|shutdown (?:requested|complete)|validation [a-z-]+ [0-9]+|stage (?:panel|blank|transformer) [0-9]+ [a-zA-Z0-9.-]+)', line.rstrip()):
                            print(line.rstrip(), flush=True)
                    if end:
                        break
                    done.wait(5)

        listener = threading.Thread(target=trace)
        listener.start()
        log = Path(f"build/ctest-{row}.log")
        try:
            with log.open("wb") as stream, subprocess.Popen(
                command, env=env, stdout=stream, stderr=subprocess.STDOUT
            ) as process:
                record("CTest started")
                status = process.wait()
        finally:
            done.set()
            listener.join()
        record(f"CTest exit {status}")
        with log.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                # The local log can contain paths and process arguments.
                if re.fullmatch(r"[ 0-9/]*Test #[0-9]+: " + re.escape(QT) +
                                r"[. ]+(?:Passed|[*]+Failed)[ 0-9.]+sec", line.rstrip()):
                    print(line.rstrip(), flush=True)
        if status:
            raise SystemExit(status)
        verify(report, [QT])
        xml = ET.parse(f"build/equipment-journeys-{row}.xml").getroot()
        if xml.get("name") != "JuliaDraftingIntegrationTests":
            raise SystemExit("Unexpected Qt test class")
        results = xml.findall("./TestFunction[@name='quickInsertEquipment']/Incident")
        if [(i.findtext("DataTag"), i.get("type")) for i in results] != [(row, "pass")]:
            raise SystemExit(f"Missing or unsuccessful Qt journey {row}")
        events = path.read_text(encoding="utf-8").splitlines()
        series = "blank" if row == "blank" else "panel"
        for pattern in (r"Drawing Service exit -?[0-9]+ [01] [0-9]+", r"Drawing Service state 0 [0-9]+", r"Drawing Service response 1 1 [0-9]+",
                        rf"Drawing stage {series} [0-9]+ reopened"):
            if not any(re.fullmatch(pattern, line) for line in events):
                raise SystemExit(f"Missing progress for {row} matching {pattern}")
        if row == "pump-station":
            for event in ("rejected-return", "inline-checked", "corrected"):
                if f"Drawing validation {event} 0" not in events:
                    raise SystemExit("Missing validation event " + event)
        if "Drawing shutdown complete" not in events:
            raise SystemExit("Missing Service shutdown confirmation")
        record("Qt journey passed " + row)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "outcomes" and sys.argv[2] in ROWS:
        outcomes(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == "feeder":
        feeder(sys.argv[2], sys.argv[3])
    elif sys.argv[1:] == ["service"]:
        service()
    elif len(sys.argv) == 2 and sys.argv[1] in ROWS:
        journey(sys.argv[1])
    else:
        raise SystemExit("Expected feeder, service, blank or pump-station")
