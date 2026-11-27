#!/usr/bin/env python3
"""Reset a renderer benchmark image and fail when production rendering exceeds the frame budget.

Run using ESP-IDF Python: python tools/check_aquarium_performance.py --port /dev/cu.usbmodem21301
Requires pyserial and esptool. Build with BOX0_AQUARIUM_BENCHMARK=ON for isolated rendering,
or =UI for the full UI gate: python tools/check_aquarium_performance.py --port PORT --ui.
This resets the target but neither flashes it nor writes its persistent storage.
"""
import argparse
import re
import statistics
import time
import serial
from esptool.reset import HardReset


def main():
    """Reset the device and check isolated one/three-fish timings or full UI callback cadence."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    parser.add_argument('--budget-ms', type=float, default=40)
    parser.add_argument('--timeout', type=float, default=50)
    parser.add_argument('--ui', action='store_true', help='Check a BOX0_AQUARIUM_BENCHMARK=UI image')
    parser.add_argument('--frame-budget-ms', type=float, default=50)
    args = parser.parse_args()
    groups = {1: [], 3: []}
    ui_samples = []
    port = serial.Serial(port=None, baudrate=115200, timeout=.2)
    port.dtr = False
    port.rts = False
    port.port = args.port
    port.open()
    try:
        port.reset_input_buffer()
        HardReset(port, uses_usb=True).reset()
        end = time.monotonic() + args.timeout
        while time.monotonic() < end:
            line = port.readline().decode('utf-8', errors='replace')
            if args.ui:
                metric = re.search(r'aquarium.*scene render avg=(\d+) us peak=(\d+) us interval_us=(\d+) interval_peak_us=(\d+)', line)
                if metric:
                    sample = tuple(int(value) / 1000 for value in metric.groups())
                    ui_samples.append(sample)
                    print(line.strip(), flush=True)
                    print(f'UI render mean/peak={sample[0]:.3f}/{sample[1]:.3f} ms; callback interval mean/peak={sample[2]:.3f}/{sample[3]:.3f} ms', flush=True)
                    if len(ui_samples) == 3:
                        break
            result = re.search(r'AQPERF.*residents=(\d+) frame=(\d+) render_us=(\d+)', line)
            if result:
                residents, frame, elapsed = map(int, result.groups())
                groups[residents].append(elapsed / 1000)
                print(f'{residents} fish frame {frame}: {elapsed / 1000:.3f} ms', flush=True)
            if 'AQPERF' in line and 'done' in line:
                break
            if any(marker in line for marker in ('Guru Meditation', 'assert failed', 'CORRUPT HEAP')):
                raise SystemExit('FAIL: device runtime failure')
    finally:
        port.close()
    if args.ui:
        if len(ui_samples) != 3:
            raise SystemExit('INCOMPLETE: expected three UI windows; check UI benchmark image/page')
        if any(sample[1] > args.budget_ms or sample[2] > args.frame_budget_ms for sample in ui_samples):
            raise SystemExit('FAIL: full UI render or callback interval exceeded budget')
        print('PASS: full LVGL/LCD/BLE workload meets render/callback budgets; not an optical FPS measurement')
        return
    for residents, samples in groups.items():
        if len(samples) != 5:
            raise SystemExit(f'INCOMPLETE: {residents} fish returned {len(samples)}/5 samples; check benchmark image')
        print(f'{residents} fish mean={statistics.mean(samples):.3f} ms peak={max(samples):.3f} ms')
    if any(max(samples) > args.budget_ms for samples in groups.values()):
        raise SystemExit(f'FAIL: render exceeded {args.budget_ms:.1f} ms frame budget')
    print(f'PASS: all device frames meet {args.budget_ms:.1f} ms render budget (LCD/BLE excluded)')


if __name__ == '__main__':
    main()
