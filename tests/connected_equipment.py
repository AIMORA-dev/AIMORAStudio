# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Check connected CTest and Qt results and retain only synthetic journey progress."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

QT = "aimora.julia-drafting.quickInsertEquipment"
ROWS = ("blank", "pump-station")
SERVICE = {"aimora.julia-equipment." + part for part in (
    "transformer_inputs", "winding_metadata", "industrial_equipment", "industrial_placement"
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
        with subprocess.Popen(command, env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              text=True, encoding="utf-8", errors="replace") as process:
            for line in process.stdout:
                # Do not publish process arguments, environment or protocol payloads.
                event = re.search(r'Drawing (?:Service (?:state|response)|stage) [a-zA-Z0-9 ".-]+$', line)
                if event:
                    print(event.group().rstrip(), flush=True)
                elif re.search(r"FAIL!|QFATAL|Loc:|Test #.*(?:Passed|Failed|Exception)", line):
                    print(line.rstrip(), flush=True)
            status = process.wait()
        record(f"CTest exit {status}")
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
        for pattern in (r"Drawing Service state 0 [0-9]+", r"Drawing Service response 1 1 [0-9]+",
                        rf"Drawing stage {series} [0-9]+ reopened"):
            if not any(re.fullmatch(pattern, line) for line in events):
                raise SystemExit(f"Missing progress for {row} matching {pattern}")
        record("Qt journey passed " + row)


if __name__ == "__main__":
    if sys.argv[1:] == ["service"]:
        service()
    elif len(sys.argv) == 2 and sys.argv[1] in ROWS:
        journey(sys.argv[1])
    else:
        raise SystemExit("Expected service, blank or pump-station")
