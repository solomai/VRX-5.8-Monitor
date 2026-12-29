"""Shows the errors from the logs of a GitHub run as annotations: python3 failures.py FOLDER"""
import re
import sys
from pathlib import Path

ERROR = re.compile(r"error[: ]|FAIL|undefined|not found|Error|did not pass|fatal|Assertion|\*\*\*", re.I)


def show(title, lines):
    text = "\n".join(lines).replace("%", "%25").replace("\r", "").replace("\n", "%0A")
    print(f"::error title={title}::{text}")


for log in sorted(Path(sys.argv[1]).glob("*.txt")):
    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
    shown = [n for n, line in enumerate(lines) if ERROR.search(line) and not line.startswith(("+ ", "["))]
    if not shown:
        continue
    near = sorted({k for n in shown[:40] for k in range(n, min(n + 4, len(lines)))})
    show(log.stem, [lines[k][:400] for k in near][:150])
    show(log.stem + ", the end", [line[:400] for line in lines[-40:]])
