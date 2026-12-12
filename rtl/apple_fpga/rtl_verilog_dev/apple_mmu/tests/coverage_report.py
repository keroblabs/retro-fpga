#!/usr/bin/env python3
"""Report LCOV line/branch coverage, with one reviewed unreachable default."""
import json
import sys
from pathlib import Path

sources = {}
branches = {}
current = None
for line in Path(sys.argv[1]).read_text().splitlines():
    if line.startswith("SF:"):
        name = line[3:]
        current = name if "/tests/" not in name else None
        if current:
            sources.setdefault(current, {})
            branches.setdefault(current, {})
    elif current and line.startswith("DA:"):
        number, hits, *_ = line[3:].split(",")
        counts = sources[current]
        counts[int(number)] = counts.get(int(number), 0) + int(hits)
    elif current and line.startswith("BRDA:"):
        number, block, branch, hits = line[5:].split(",")
        key = (int(number), int(block), int(branch))
        branches[current][key] = branches[current].get(key, 0) + (0 if hits == "-" else int(hits))

summary = {}
failures = []
required = {"verilog/apple_mmu/mmu_addr.v", "verilog/apple_mmu/mmu_addr16.v",
            "verilog/apple_mmu/mmu_slot_ctrl.v", "verilog/softswitch/softswitch.v"}
if not required <= sources.keys():
    failures.append(f"Missing expected RTL coverage: {sorted(required - sources.keys())}")
for name, counts in sorted(sources.items()):
    uncovered = [number for number, hits in sorted(counts.items()) if not hits]
    total = len(counts)
    hit = total - len(uncovered)
    missed_branches = [list(key) for key, hits in sorted(branches[name].items()) if not hits]
    branch_total = len(branches[name])
    branch_hit = branch_total - len(missed_branches)
    # The outer addr_status_read guard allows exactly 11..1F. All fifteen
    # values have explicit case arms, so this default has no legal input.
    # Keep it visible in raw statistics; fail if the reviewed location changes.
    waived = []
    if name == "verilog/softswitch/softswitch.v" and 204 in uncovered:
        if Path(name).read_text().splitlines()[203].strip() == "default: cpu_dout = 8'h00;":
            waived = [204]
    summary[name] = {"hit": hit, "instrumented_lines": total, "uncovered_lines": uncovered,
                     "branch_hit": branch_hit, "instrumented_branches": branch_total,
                     "uncovered_branches": missed_branches, "reviewed_unreachable_lines": waived}
    print(f"COVERAGE {name}: {hit}/{total} instrumented lines"
          f", {branch_hit}/{branch_total} branches"
          + (f"; uncovered {uncovered}, reviewed unreachable {waived}" if uncovered else ""))
    if set(uncovered) - set(waived) or missed_branches:
        failures.append(f"Uncovered reachable lines/branches in {name}")
Path(sys.argv[2]).write_text(json.dumps(summary, indent=2) + "\n")
if failures:
    sys.exit("\n".join(failures))
