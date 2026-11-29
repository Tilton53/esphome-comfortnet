"""Build and execute only the pinned ESPHome native synthetic fixture."""

from importlib.metadata import version
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def main():
    installed = version("esphome")
    if installed != "2026.11.1":
        raise SystemExit(f"Requires ESPHome exactly 2026.11.1 (found {installed})")

    tests = Path(__file__).resolve().parent
    with TemporaryDirectory(prefix="autotune-host-") as tmp:
        root = Path(tmp)
        (root / "tests").mkdir()
        support = Path("components/comfortnet_furnace_support")
        (root / support).mkdir(parents=True)
        for rel in (
            "tests/autotune_host.yaml", "tests/autotune_host.h",
            support / "supply_heat_guard.h", support / "manual_autotune.h",
        ):
            shutil.copyfile(tests.parent / rel, root / rel)
        env = {
            **os.environ,
            "PATH": str(Path(sys.executable).parent) + os.pathsep + os.environ.get("PATH", ""),
            "ESPHOME_PREFDIR": str(root / "prefs"),
            "ESPHOME_BUILD_PATH": str(root / "build"),
        }
        yaml = root / "tests/autotune_host.yaml"
        subprocess.run([sys.executable, "-m", "esphome", "compile", str(yaml)], env=env, check=True, timeout=180)
        programs = list(root.rglob("program"))
        if len(programs) != 1 or not programs[0].is_file():
            raise SystemExit("Expected exactly one native executable")
        cases = (
            "heat-near-target", "cool-near-target", "target-cutoff", "supply-derating", "supply-limit",
            "invalid-supply", "stale-supply", "invalid-sensor", "stale", "lost-bus", "damper-lost", "timeout", "cancel",
            "restart",
        )
        for case in cases:
            if case == "restart" and (root / "prefs/autotune-host.prefs").stat().st_size == 0:
                raise SystemExit("Cancel case did not write test preferences")
            subprocess.run(programs, env={**env, "AUTOTUNE_CASE": case}, check=True, timeout=10)

        for case in (
            "abort", "shutdown", "interrupt", "lost-bus", "mode", "target", "stale-input", "fault",
            "competing", "supply", "near-target", "no-actual", "timeout", "crossing", "start-window", "start-diagnostics",
        ):
            manual_env = {**env, "ESPHOME_PREFDIR": str(root / f"prefs-{case}")}
            subprocess.run(programs, env={**manual_env, "AUTOTUNE_CASE": f"manual-{case}"}, check=True, timeout=10)
            if case in ("abort", "shutdown", "interrupt"):
                subprocess.run(
                    programs, env={**manual_env, "AUTOTUNE_CASE": f"manual-recover-{case}"}, check=True, timeout=10
                )

    # Source-level regression, not a bus transmission assertion.
    source = (tests.parent / "packages/furnace_site/supervisor.yaml").read_text()
    normal = source.split("if (!full_pass) return;", 1)[1].split("  - id: check_thermal_observation_inputs", 1)[0]
    tokens = ("furnace_set_fan_demand(", "CommandType::DEHUMIDIFICATION_DEMAND", "supply_probe.limit(",
              "CommandType::HEAT_DEMAND", "CommandType::COOL_DEMAND")
    positions = [normal.index(token) for token in tokens]
    if positions != sorted(positions) or any(normal.count(token) != 1 for token in tokens):
        raise SystemExit("Nominal supervisor command/guard order changed")
    print("PASS nominal source command and supply guard order")


if __name__ == "__main__":
    main()
