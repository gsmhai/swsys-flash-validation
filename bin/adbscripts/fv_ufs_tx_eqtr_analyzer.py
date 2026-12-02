"""
Linux_UFS_TX_EQTR_analyzer.py
==============================
UFS TX Equalization Training Record (EQTR) analyzer.

Can be used as:
  1. A standalone CLI tool  (python Linux_UFS_TX_EQTR_analyzer.py ...)
  2. An importable Python module  (import Linux_UFS_TX_EQTR_analyzer as eqtr)

Public API
----------
High-level convenience functions (recommended entry points):

    run_from_files(log_files, out_dir=None)
        Parse one or more log files and generate CSV + plots.

    run_from_adb(gear, serial=None, out_dir=None, collect_only=False)
        Read live EQTR records from a device via ADB, optionally generate outputs.

    run_retrain(gear, iterations, serial=None, inter_iteration_delay=0.0,
                out_dir=None, collect_only=False)
        Trigger TX EQ retraining N times, collect records + stats after each,
        optionally generate outputs.

Low-level functions (for custom workflows):

    parse_log_file(filepath)            -> (rows, power_mode)
    parse_eqtr_text(text)               -> (rows, power_mode)
    compute_averages(all_rows)          -> avg_rows
    compute_best_counts(all_rows)       -> win_counts dict
    write_csv_report(all_rows, path)
    write_stats_report(stats_list, path)
    plot_averaged_fom(avg_rows, power_mode, path)
    plot_best_counts(all_rows, power_mode, path)
    generate_outputs(all_rows, power_mode, out_dir)

ADB helpers:

    adb_read_eqtr_records(gear, serial=None)    -> raw text
    adb_retrain_and_collect(gear, iterations,
        serial=None, inter_iteration_delay=0.0) -> (eqtr_text, stats_list)
    adb_read_stats(serial=None)                 -> raw text

Exceptions:

    RetrainError   Raised when a retrain iteration fails; carries partial results.
"""

import re
import os
import sys
import csv
import io
import time
import argparse
import subprocess
import numpy as np
import matplotlib.pyplot as plt

__all__ = [
    # High-level API
    'run_from_files',
    'run_from_adb',
    'run_retrain',
    # Parsing
    'parse_log_file',
    'parse_eqtr_text',
    # Analysis
    'compute_averages',
    'compute_best_counts',
    'parse_tx_eq_params',
    'compute_chosen_counts',
    # Output
    'write_csv_report',
    'write_stats_report',
    'plot_averaged_fom',
    'plot_best_counts',
    'plot_fom_vs_retrain',
    'plot_combined_report',
    'generate_outputs',
    # ADB
    'adb_find_ufs_controller',
    'adb_read_eqtr_records',
    'adb_read_stats',
    'adb_trigger_retrain',
    'adb_wait_for_retrain',
    'adb_retrain_and_collect',
    'adb_collect_device_info',
    'adb_read_tx_eq_params',
    'format_device_info_block',
    'parse_device_info_from_text',
    # Exceptions
    'RetrainError',
]


# ---------------------------------------------------------------------------
# Exceptions
# ---------------------------------------------------------------------------

class RetrainError(Exception):
    """
    Raised when a retrain iteration fails.
    Carries partial results collected before the failure.

    Attributes
    ----------
    iteration  : int   — the iteration number that failed (1-based)
    eqtr_text  : str   — combined EQTR raw text from completed iterations
    stats_list : list  — stats dicts from completed iterations
    """
    def __init__(self, message, iteration, eqtr_text='', stats_list=None):
        super().__init__(message)
        self.iteration  = iteration
        self.eqtr_text  = eqtr_text
        self.stats_list = stats_list or []


# ---------------------------------------------------------------------------
# ADB helpers
# ---------------------------------------------------------------------------

def adb_run(args, serial=None):
    """Run an adb command and return (stdout, stderr, returncode)."""
    cmd = ['adb']
    if serial:
        cmd += ['-s', serial]
    cmd += args
    # Use binary mode so we can strip \r before decoding.
    # adb shell on Windows outputs \n\r sequences; text=True converts both
    # \n and \r to \n separately, producing double newlines (blank lines).
    result = subprocess.run(cmd, capture_output=True)
    stdout = result.stdout.replace(b'\r', b'').decode('utf-8', errors='replace')
    stderr = result.stderr.decode('utf-8', errors='replace')
    return stdout, stderr, result.returncode


def adb_find_ufs_controller(serial=None):
    """
    Find the UFS host controller directory under /sys/kernel/debug/ufshcd/.

    Returns
    -------
    str  Full debugfs path, e.g. '/sys/kernel/debug/ufshcd/1d84000.ufshc'

    Raises
    ------
    RuntimeError  If ADB fails or no controller is found.
    """
    stdout, stderr, rc = adb_run(['shell', 'ls', '/sys/kernel/debug/ufshcd/'], serial)
    if rc != 0:
        raise RuntimeError(f"ADB ls failed: {stderr.strip()}")
    entries = stdout.split()
    for entry in entries:
        if 'ufs' in entry.lower():
            return f'/sys/kernel/debug/ufshcd/{entry.strip()}'
    if entries:
        return f'/sys/kernel/debug/ufshcd/{entries[0].strip()}'
    raise RuntimeError("No UFS controller found under /sys/kernel/debug/ufshcd/")


def adb_read_eqtr_records(gear, serial=None):
    """
    Read device and host TX EQTR records from a live Android device via ADB.

    Parameters
    ----------
    gear   : int  HS gear number (1–6)
    serial : str  ADB device serial (optional)

    Returns
    -------
    str  Combined raw text of device + host records, ready for parse_eqtr_text().

    Raises
    ------
    RuntimeError  If no data could be read.
    """
    ctrl_path = adb_find_ufs_controller(serial)
    gear_path = f'{ctrl_path}/tx_eq_hs_gear{gear}'
    print(f"ADB: reading from {gear_path}")

    combined = ''
    for record_file in ['device_tx_eqtr_record', 'host_tx_eqtr_record']:
        path = f'{gear_path}/{record_file}'
        stdout, stderr, rc = adb_run(['shell', 'cat', path], serial)
        if rc != 0:
            print(f"WARNING: could not read {path}: {stderr.strip()}")
            continue
        combined += stdout + '\n'

    if not combined.strip():
        raise RuntimeError(f"No EQTR data read from gear {gear}. "
                           "Check that the device is connected and the gear has been trained.")
    return combined


def adb_get_record_index(gear, serial=None):
    """Read the current 'Most recent record index' from device_tx_eqtr_record."""
    ctrl_path = adb_find_ufs_controller(serial)
    path = f'{ctrl_path}/tx_eq_hs_gear{gear}/device_tx_eqtr_record'
    stdout, _, _ = adb_run(['shell', 'cat', path], serial)
    m = re.search(r'Most recent record index:\s*(\d+)', stdout)
    return int(m.group(1)) if m else None


def adb_trigger_retrain(gear, serial=None):
    """
    Write 'retrain' to tx_eq_ctrl to trigger a TX EQ retraining.

    Raises
    ------
    RuntimeError  If the ADB write command fails.
    """
    ctrl_path = adb_find_ufs_controller(serial)
    ctrl_path_node = f'{ctrl_path}/tx_eq_hs_gear{gear}/tx_eq_ctrl'
    _, stderr, rc = adb_run(['shell', f'echo retrain > {ctrl_path_node}'], serial)
    if rc != 0:
        raise RuntimeError(f"Failed to trigger retrain: {stderr.strip()}")
    print("  Retrain triggered.")


def adb_wait_for_retrain(gear, serial=None, prev_index=None, timeout=120, poll_interval=2):
    """
    Poll device_tx_eqtr_record until the record index increments (or timeout).

    Parameters
    ----------
    gear          : int   HS gear number
    serial        : str   ADB device serial (optional)
    prev_index    : int   Record index before the retrain was triggered
    timeout       : int   Maximum seconds to wait (default 120)
    poll_interval : int   Polling interval in seconds (default 2)

    Returns
    -------
    int  New record index after retraining completes.

    Raises
    ------
    RuntimeError  If the timeout expires before the index changes.
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        time.sleep(poll_interval)
        idx = adb_get_record_index(gear, serial)
        if idx is not None and (prev_index is None or idx != prev_index):
            print(f"  Retraining complete. New record index: {idx}")
            return idx
    raise RuntimeError(f"Timeout ({timeout}s) waiting for retrain to complete.")


def adb_read_stats(serial=None):
    """
    Read the UFS error/performance stats node.

    Parameters
    ----------
    serial : str  ADB device serial (optional)

    Returns
    -------
    str  Raw content of /sys/kernel/debug/ufshcd/<ctrl>/stats,
         or '' if the node is unavailable (non-fatal).
    """
    ctrl_path = adb_find_ufs_controller(serial)
    path = f'{ctrl_path}/stats'
    stdout, stderr, rc = adb_run(['shell', 'cat', path], serial)
    if rc != 0:
        print(f"  WARNING: could not read stats: {stderr.strip()}")
        return ''
    return stdout


def adb_collect_device_info(serial=None):
    """
    Collect basic UFS device and platform info via ADB.
    Best-effort: missing items are stored as '' (no abort on failure).

    Returns
    -------
    dict with keys:
        manufacturer_name, product_name, product_revision,
        specification_version, ufshcd_params,
        platform_model, meta_build_info
    """
    info = {
        'manufacturer_name':     '',
        'product_name':          '',
        'product_revision':      '',
        'specification_version': '',
        'ufshcd_params':         '',
        'platform_model':        '',
        'meta_build_info':       '',
    }

    def _cat(path):
        stdout, _, rc = adb_run(['shell', 'cat', path], serial)
        return stdout.strip().replace('\x00', '').strip() if rc == 0 else ''

    try:
        ctrl_path = adb_find_ufs_controller(serial)
        ctrl_name = ctrl_path.split('/')[-1]
        sysfs_dev = f'/sys/devices/platform/soc/{ctrl_name}'
        info['manufacturer_name']     = _cat(f'{sysfs_dev}/string_descriptors/manufacturer_name')
        info['product_name']          = _cat(f'{sysfs_dev}/string_descriptors/product_name')
        info['product_revision']      = _cat(f'{sysfs_dev}/string_descriptors/product_revision')
        info['specification_version'] = _cat(f'{sysfs_dev}/device_descriptor/specification_version')
    except RuntimeError:
        pass

    stdout, _, rc = adb_run(['shell', 'ls', '/sys/module/ufshcd_core/parameters/'], serial)
    if rc == 0:
        # Filter to valid parameter filenames only (guard against ls error text in stdout)
        fnames = [f for f in stdout.split() if re.match(r'^\w+$', f)]
        params = [f'{f}={_cat(f"/sys/module/ufshcd_core/parameters/{f}")}'
                  for f in fnames]
        info['ufshcd_params'] = ', '.join(params)

    info['platform_model']  = _cat('/proc/device-tree/model')
    info['meta_build_info'] = _cat('/vendor/firmware_mnt/verinfo/ver_info.txt')

    return info


def format_device_info_block(info):
    """Format device info as a commented header block for raw log files."""
    meta = info['meta_build_info'] or '(unavailable)'
    meta_str = ('\n#                 ').join(meta.splitlines())
    return (
        '# === Device Info ===\n'
        f'# Manufacturer  : {info["manufacturer_name"]     or "(unavailable)"}\n'
        f'# Product Name  : {info["product_name"]           or "(unavailable)"}\n'
        f'# FW Version    : {info["product_revision"]       or "(unavailable)"}\n'
        f'# Spec Version  : {info["specification_version"]  or "(unavailable)"}\n'
        f'# UFSHCD Params : {info["ufshcd_params"]          or "(unavailable)"}\n'
        f'# Platform Model: {info["platform_model"]         or "(unavailable)"}\n'
        f'# Meta Build    : {meta_str}\n'
        '# ===================\n\n'
    )


def parse_device_info_from_text(text):
    """
    Extract device info from a raw log written by format_device_info_block().
    Returns a dict with the same keys as adb_collect_device_info().
    All values are '' if the header block is not present.
    """
    info = {
        'manufacturer_name':     '',
        'product_name':          '',
        'product_revision':      '',
        'specification_version': '',
        'ufshcd_params':         '',
        'platform_model':        '',
        'meta_build_info':       '',
    }
    for key, pattern in [
        ('manufacturer_name',     r'# Manufacturer\s*:\s*(.+)'),
        ('product_name',          r'# Product Name\s*:\s*(.+)'),
        ('product_revision',      r'# FW Version\s*:\s*(.+)'),
        ('specification_version', r'# Spec Version\s*:\s*(.+)'),
        ('ufshcd_params',         r'# UFSHCD Params\s*:\s*(.+)'),
        ('platform_model',        r'# Platform Model\s*:\s*(.+)'),
        ('meta_build_info',       r'# Meta Build\s*:\s*(.+)'),
    ]:
        m = re.search(pattern, text)
        if m:
            info[key] = m.group(1).strip().replace('\x00', '').strip()
    return info


def adb_read_tx_eq_params(gear, serial=None):
    """
    Read current TX EQ params (device and host) for the given gear.
    Non-fatal: returns '' for any file that cannot be read.

    Parameters
    ----------
    gear   : int  HS gear number (1–6)
    serial : str  ADB device serial (optional)

    Returns
    -------
    str  Combined raw text of device_tx_eq_params + host_tx_eq_params.
    """
    ctrl_path = adb_find_ufs_controller(serial)
    gear_path = f'{ctrl_path}/tx_eq_hs_gear{gear}'
    combined = ''
    for param_file in ['device_tx_eq_params', 'host_tx_eq_params']:
        path = f'{gear_path}/{param_file}'
        stdout, stderr, rc = adb_run(['shell', 'cat', path], serial)
        if rc != 0:
            print(f"  WARNING: could not read {param_file}: {stderr.strip()}")
        else:
            combined += stdout + '\n'
    return combined


def adb_retrain_and_collect(gear, iterations, serial=None, inter_iteration_delay=0.0):
    """
    Trigger TX EQ retraining N times, collecting EQTR records and error stats
    after each iteration.

    Parameters
    ----------
    gear                   : int    HS gear number (1–6)
    iterations             : int    Number of retrain cycles to run
    serial                 : str    ADB device serial (optional)
    inter_iteration_delay  : float  Extra seconds to wait between iterations (default 0)

    Returns
    -------
    (eqtr_text, stats_list)
        eqtr_text  : str   Combined raw EQTR text from all iterations
        stats_list : list  List of dicts: {'iteration', 'record_index', 'stats'}

    Raises
    ------
    RetrainError  If any iteration fails (trigger / timeout / read).
                  The exception carries partial results from completed iterations.
    """
    eqtr_text = ''
    stats_list = []
    current_index = adb_get_record_index(gear, serial)
    print(f"Starting record index: {current_index}")

    # Initial snapshot before any retraining
    print("Reading initial TX EQ params and EQTR records ...")
    eqtr_text += '# --- Initial state (before retraining) --- TX EQ params & TX EQTR records ---\n'
    eqtr_text += adb_read_tx_eq_params(gear, serial)   # non-fatal
    try:
        eqtr_text += adb_read_eqtr_records(gear, serial)
    except RuntimeError as e:
        print(f"  WARNING: could not read initial EQTR records: {e}")

    for i in range(1, iterations + 1):
        print(f"\n--- Iteration {i}/{iterations} ---")

        try:
            adb_trigger_retrain(gear, serial)
        except RuntimeError as e:
            raise RetrainError(
                f"Iteration {i}: failed to trigger retrain — {e}",
                iteration=i, eqtr_text=eqtr_text, stats_list=stats_list)

        try:
            new_index = adb_wait_for_retrain(gear, serial, prev_index=current_index)
        except RuntimeError as e:
            raise RetrainError(
                f"Iteration {i}: retrain did not complete — {e}",
                iteration=i, eqtr_text=eqtr_text, stats_list=stats_list)

        current_index = new_index

        try:
            text = adb_read_eqtr_records(gear, serial)
        except RuntimeError as e:
            raise RetrainError(
                f"Iteration {i}: failed to read EQTR records after retrain — {e}",
                iteration=i, eqtr_text=eqtr_text, stats_list=stats_list)

        print("  Reading TX EQ params after retrain ...")
        eqtr_text += f'\n# --- retrain iteration {i} --- TX EQ params & TX EQTR records ---\n'
        eqtr_text += adb_read_tx_eq_params(gear, serial)   # non-fatal
        eqtr_text += text

        print("  Reading error stats ...")
        stats_text = adb_read_stats(serial)   # non-fatal
        stats_list.append({
            'iteration':    i,
            'record_index': current_index,
            'stats':        stats_text,
        })

        if inter_iteration_delay > 0 and i < iterations:
            print(f"  Waiting {inter_iteration_delay}s before next iteration ...")
            time.sleep(inter_iteration_delay)

    return eqtr_text, stats_list


# ---------------------------------------------------------------------------
# Log parser
# ---------------------------------------------------------------------------

def parse_log_file(filepath):
    """
    Parse a TX EQTR log file.

    Parameters
    ----------
    filepath : str  Path to the log file.

    Returns
    -------
    (rows, power_mode)
        rows       : list of dicts with keys:
                     side, record_index, timestamp_us, lane,
                     preshoot, deemphasis, fom
        power_mode : str  e.g. 'HS-G6, Rate-B'
    """
    with open(filepath, 'r', encoding='utf-8', errors='replace') as f:
        text = f.read()
    return parse_eqtr_text(text, source=os.path.basename(filepath))


def parse_eqtr_text(text, source='adb'):
    """
    Parse TX EQTR record text (from a file or ADB output).

    Parameters
    ----------
    text   : str  Raw log text (may contain shell noise — it is ignored).
    source : str  Label used in debug messages (optional).

    Returns
    -------
    (rows, power_mode)
        rows       : list of dicts with keys:
                     side, record_index, timestamp_us, lane,
                     preshoot, deemphasis, fom
        power_mode : str  e.g. 'HS-G6, Rate-B'
    """
    rows = []
    power_mode = ''
    current_side = None
    current_lane = None
    current_meta = {}
    skip_section = False   # True while inside the initial-state section

    for line in text.splitlines():
        line = line.rstrip('\r')

        # Skip EQTR records that belong to the initial state (pre-retrain snapshot).
        # The initial-state section ends when the first retrain iteration marker appears.
        if re.search(r'#\s*---\s*Initial state', line, re.IGNORECASE):
            skip_section = True
            current_side = None
            current_lane = None
            current_meta = {}
            continue
        if re.search(r'#\s*---\s*retrain iteration\s+\d+', line, re.IGNORECASE):
            skip_section = False
            current_side = None
            current_lane = None
            current_meta = {}
            continue
        if skip_section:
            continue

        if re.search(r'Device TX EQTR record summary', line, re.IGNORECASE):
            current_side = 'device'
            current_lane = None
            current_meta = {}
            continue
        if re.search(r'Host TX EQTR record summary', line, re.IGNORECASE):
            current_side = 'host'
            current_lane = None
            current_meta = {}
            continue

        if current_side is None:
            continue

        m = re.search(r'Target Power Mode:\s*(.+)', line)
        if m:
            current_meta['power_mode'] = m.group(1).strip()
            if not power_mode:
                power_mode = current_meta['power_mode']
            continue

        m = re.search(r'Most recent record index:\s*(\d+)', line)
        if m:
            current_meta['record_index'] = int(m.group(1))
            continue

        m = re.search(r'Most recent record timestamp:\s*(\d+)\s*us', line)
        if m:
            current_meta['timestamp_us'] = int(m.group(1))
            continue

        m = re.search(r'TX Lane (\d+) FOM', line)
        if m:
            current_lane = int(m.group(1))
            continue

        if current_lane is None:
            continue

        if re.match(r'^\s*\\', line):
            continue

        m = re.match(r'^\s*(\d)\s+(.+)$', line)
        if m:
            ps = int(m.group(1))
            tokens = m.group(2).split()
            for de, tok in enumerate(tokens):
                if de >= 8:
                    break
                if tok in ('-', 'x'):
                    continue
                try:
                    fom = int(tok)
                except ValueError:
                    continue
                rows.append({
                    'side':         current_side,
                    'record_index': current_meta.get('record_index', ''),
                    'timestamp_us': current_meta.get('timestamp_us', ''),
                    'lane':         current_lane,
                    'preshoot':     ps,
                    'deemphasis':   de,
                    'fom':          fom,
                })

    return rows, power_mode


# ---------------------------------------------------------------------------
# Analysis
# ---------------------------------------------------------------------------

def compute_averages(all_rows):
    """
    Compute averaged FOM per (side, lane, preshoot, deemphasis) across all records.

    Parameters
    ----------
    all_rows : list  Rows as returned by parse_eqtr_text() / parse_log_file().

    Returns
    -------
    list of dicts with keys:
        side, lane, preshoot, deemphasis, num_records, averaged_fom
    Sorted: host first, then device; by lane → preshoot → deemphasis.
    """
    from collections import defaultdict
    totals = defaultdict(list)
    for row in all_rows:
        key = (row['side'], row['lane'], row['preshoot'], row['deemphasis'])
        totals[key].append(row['fom'])

    side_order = {'host': 0, 'device': 1}
    avg_rows = []
    for (side, lane, ps, de), foms in totals.items():
        avg_rows.append({
            'side':         side,
            'lane':         lane,
            'preshoot':     ps,
            'deemphasis':   de,
            'num_records':  len(foms),
            'averaged_fom': round(sum(foms) / len(foms), 2),
        })

    avg_rows.sort(key=lambda r: (
        side_order.get(r['side'], 9), r['lane'], r['preshoot'], r['deemphasis']
    ))
    return avg_rows


def compute_best_counts(all_rows):
    """
    For each record, find the (PS, DE) with the highest FOM per (side, lane).
    Count how many times each (PS, DE) wins across all records.

    Parameters
    ----------
    all_rows : list  Rows as returned by parse_eqtr_text().

    Returns
    -------
    dict  Keys: (side, lane, preshoot, deemphasis) → win count (int)
    """
    from collections import defaultdict
    groups = defaultdict(list)
    for row in all_rows:
        groups[(row['record_index'], row['side'], row['lane'])].append(row)

    win_counts = defaultdict(int)
    for (_, side, lane), rows in groups.items():
        best_fom = max(r['fom'] for r in rows)
        for r in rows:
            if r['fom'] == best_fom:
                win_counts[(side, lane, r['preshoot'], r['deemphasis'])] += 1
    return win_counts


def parse_tx_eq_params(text):
    """
    Parse the firmware-chosen TX EQ (PreShoot, DeEmphasis) settings from raw log text.

    These appear in blocks like:
        # --- Initial state (before retraining) --- TX EQ params & TX EQTR records ---
        Device TX EQ PreShoot Cap: ...
        TX EQ setting for HS-G6, Rate-B:
        TX Lane 0 - PreShoot: 4, DeEmphasis: 0, Pre-Coding not enabled
        ...
        Host TX EQ PreShoot Cap: ...
        TX Lane 0 - PreShoot: 0, DeEmphasis: 0, Pre-Coding not enabled

    Parameters
    ----------
    text : str  Raw log text (file content or ADB output).

    Returns
    -------
    list of dicts with keys:
        iteration  : int   0 = initial state, 1..N = retrain iterations
        side       : str   'device' or 'host'
        lane       : int
        preshoot   : int
        deemphasis : int
    """
    chosen = []
    current_iteration = 1   # default for single-read logs (no iteration markers)
    current_side = None

    for line in text.splitlines():
        line = line.rstrip('\r')

        # Retrain iteration marker: # --- retrain iteration N ---
        m = re.search(r'#\s*---\s*retrain iteration\s+(\d+)', line, re.IGNORECASE)
        if m:
            current_iteration = int(m.group(1))
            current_side = None
            continue

        # Initial-state marker
        if re.search(r'#\s*---\s*Initial state', line, re.IGNORECASE):
            current_iteration = 0
            current_side = None
            continue

        # Side detection (must come before the TX Lane lines)
        if re.search(r'\bDevice TX EQ\b', line, re.IGNORECASE):
            current_side = 'device'
            continue
        if re.search(r'\bHost TX EQ\b', line, re.IGNORECASE):
            current_side = 'host'
            continue

        if current_side is None:
            continue

        # TX Lane chosen setting line
        m = re.match(
            r'\s*TX Lane\s+(\d+)\s*-\s*PreShoot:\s*(\d+),\s*DeEmphasis:\s*(\d+)',
            line)
        if m:
            chosen.append({
                'iteration':  current_iteration,
                'side':       current_side,
                'lane':       int(m.group(1)),
                'preshoot':   int(m.group(2)),
                'deemphasis': int(m.group(3)),
            })

    return chosen


def compute_chosen_counts(chosen_params):
    """
    Count how many times each firmware-chosen (PS, DE) appears per (side, lane).

    Parameters
    ----------
    chosen_params : list  Output of parse_tx_eq_params().

    Returns
    -------
    dict  Keys: (side, lane, preshoot, deemphasis) → count (int)
    """
    from collections import defaultdict
    counts = defaultdict(int)
    for p in chosen_params:
        counts[(p['side'], p['lane'], p['preshoot'], p['deemphasis'])] += 1
    return counts


# ---------------------------------------------------------------------------
# Output helpers
# ---------------------------------------------------------------------------

CSV_FIELDS = ['side', 'timestamp_us', 'record_index', 'lane', 'preshoot', 'deemphasis', 'fom']
AVG_FIELDS = ['side', 'num_records', 'lane', 'preshoot', 'deemphasis', 'averaged_fom']


def power_mode_to_stem(power_mode):
    """'HS-G6, Rate-B' -> 'HS-G6_Rate-B'"""
    return power_mode.replace(' ', '').replace(',', '_')


def _timestamp():
    """Return the current local time as a filename-safe string, e.g. '20260720_143059'."""
    return time.strftime('%Y%m%d_%H%M%S')


def write_csv_report(all_rows, report_path):
    """
    Write a CSV report with two sections:
      Section 1 — averaged FOM per (side, lane, PS, DE)
      Section 2 — per-record raw FOM data

    Parameters
    ----------
    all_rows    : list  Rows from parse_eqtr_text().
    report_path : str   Destination file path.
    """
    avg_rows = compute_averages(all_rows)

    with open(report_path, 'w', newline='', encoding='utf-8') as f:
        avg_writer = csv.DictWriter(f, fieldnames=AVG_FIELDS)
        avg_writer.writeheader()
        avg_writer.writerows(avg_rows)
        f.write('\n')

        rec_writer = csv.DictWriter(f, fieldnames=CSV_FIELDS)
        rec_writer.writeheader()
        prev_index = None
        for row in all_rows:
            if prev_index is not None and row['record_index'] != prev_index:
                f.write('\n')
            rec_writer.writerow(row)
            prev_index = row['record_index']

    print(f"Written {len(all_rows)} rows + {len(avg_rows)} avg rows -> {report_path}")


def write_stats_report(stats_list, report_path):
    """
    Write per-iteration UFS error stats to a plain-text report.

    Parameters
    ----------
    stats_list  : list  List of dicts: {'iteration', 'record_index', 'stats'}
    report_path : str   Destination file path.
    """
    with open(report_path, 'w', encoding='utf-8') as f:
        for entry in stats_list:
            f.write(f"{'='*60}\n")
            f.write(f"Iteration {entry['iteration']}  "
                    f"(record_index={entry['record_index']})\n")
            f.write(f"{'='*60}\n")
            f.write(entry['stats'].strip() if entry['stats'] else '(no stats data)')
            f.write('\n\n')
    print(f"Stats report saved -> {report_path}")


# ---------------------------------------------------------------------------
# Plots
# ---------------------------------------------------------------------------

# Mapping from (preshoot_index, deemphasis_index) to preset label
PRESET_LABEL_MAP = {
    (0, 0): 'P0',
    (0, 1): 'P1',
    (0, 2): 'P2',
    (2, 0): 'P3',
    (4, 0): 'P4',
    (2, 1): 'P5',
    (2, 2): 'P6',
    (4, 1): 'P7',
}

# TX EQ preset reference table: (Preset label, Preshoot dB, Deemphasis dB)
PRESET_TABLE = [
    ('P0', 0.0, 0.0),
    ('P1', 0.0, 0.8),
    ('P2', 0.0, 1.6),
    ('P3', 0.8, 0.0),
    ('P4', 1.6, 0.0),
    ('P5', 0.8, 0.8),
    ('P6', 0.8, 1.6),
    ('P7', 1.6, 0.8),
]

# Extra figure height (inches) reserved at the bottom for the preset table
_TABLE_HEIGHT_IN = 1.6


def _add_preset_table(fig, fig_height_in):
    """
    Add a TX EQ preset reference table at the bottom of *fig*.

    Parameters
    ----------
    fig           : matplotlib.figure.Figure
    fig_height_in : float  Total figure height in inches (used to compute placement).
    """
    col_labels = ['Preset #', 'PreShoot (dB)', 'DeEmphasis (dB)']
    table_data = [[p[0], f'{p[1]:.1f}', f'{p[2]:.1f}'] for p in PRESET_TABLE]

    # Reserve the bottom _TABLE_HEIGHT_IN inches for the table axes
    table_frac = _TABLE_HEIGHT_IN / fig_height_in
    ax_tbl = fig.add_axes([0.1, 0.005, 0.8, table_frac - 0.015])
    ax_tbl.axis('off')

    tbl = ax_tbl.table(
        cellText=table_data,
        colLabels=col_labels,
        loc='center',
        cellLoc='center',
    )
    tbl.auto_set_font_size(False)
    tbl.set_fontsize(8)
    tbl.scale(1, 1.15)

    # Style the header row
    for col_idx in range(len(col_labels)):
        tbl[0, col_idx].set_facecolor('#4472C4')
        tbl[0, col_idx].set_text_props(color='white', fontweight='bold')

    # Alternating row shading
    for row_idx in range(1, len(table_data) + 1):
        bg = '#DCE6F1' if row_idx % 2 == 0 else 'white'
        for col_idx in range(len(col_labels)):
            tbl[row_idx, col_idx].set_facecolor(bg)


def _setup_heatmap_ax(ax, matrix, tested, cmap_name, vmin, vmax, title, colorbar_label):
    masked = np.ma.masked_where(~tested, matrix)
    cmap = plt.get_cmap(cmap_name).copy()
    cmap.set_bad(color='#d0d0d0')
    im = ax.imshow(masked, cmap=cmap, aspect='auto', vmin=vmin, vmax=vmax)
    ax.set_title(title, fontsize=10)
    ax.set_xlabel('DeEmphasis')
    ax.set_ylabel('PreShoot')
    ax.set_xticks(range(8))
    ax.set_yticks(range(8))
    ax.set_xticks([x - 0.5 for x in range(1, 8)], minor=True)
    ax.set_yticks([y - 0.5 for y in range(1, 8)], minor=True)
    ax.grid(which='minor', color='white', linewidth=1.0)
    ax.tick_params(which='minor', length=0)
    plt.colorbar(im, ax=ax, label=colorbar_label)
    return im


def _device_info_subtitle(info):
    """Format device info as a compact subtitle string for plots."""
    if not info:
        return ''
    parts = []
    for key, label in [
        ('manufacturer_name',     None),
        ('product_name',          None),
        ('product_revision',      'FW'),
        ('specification_version', 'Spec'),
        ('platform_model',        'Platform'),
    ]:
        val = info.get(key, '')
        if val and val != '(unavailable)':
            parts.append(f'{label}: {val}' if label else val)
    return '  |  '.join(parts)


def plot_averaged_fom(avg_rows, power_mode, plot_path, device_info=None, include_table=True):
    """
    Save a heatmap of averaged FOM per (PreShoot, DeEmphasis) for each side and lane.

    Parameters
    ----------
    avg_rows      : list  Output of compute_averages().
    power_mode    : str   Title label, e.g. 'HS-G6, Rate-B'.
    plot_path     : str   Destination PNG file path.
    device_info   : dict  Optional device info from adb_collect_device_info() or
                          parse_device_info_from_text(); shown as subtitle if provided.
    include_table : bool  If True (default), add the preset reference table at the bottom.
                          Set to False when embedding in a combined report.
    """
    sides = ['host', 'device']
    lanes = sorted({r['lane'] for r in avg_rows})
    lookup = {(r['side'], r['lane'], r['preshoot'], r['deemphasis']): r['averaged_fom']
              for r in avg_rows}

    n_records = avg_rows[0]['num_records'] if avg_rows else 0

    fig_h = 4 * len(sides) + (_TABLE_HEIGHT_IN if include_table else 0)
    fig, axes = plt.subplots(len(sides), len(lanes),
                             figsize=(5 * len(lanes), fig_h), squeeze=False)
    subtitle = _device_info_subtitle(device_info)
    title = f'Averaged TX EQTR FOM  —  {power_mode}  (averaged over {n_records} records)'
    if subtitle:
        title += f'\n{subtitle}'
    fig.suptitle(title, fontsize=11 if subtitle else 13, fontweight='bold')

    for ri, side in enumerate(sides):
        for ci, lane in enumerate(lanes):
            matrix = np.full((8, 8), np.nan)
            tested = np.zeros((8, 8), dtype=bool)
            for ps in range(8):
                for de in range(8):
                    val = lookup.get((side, lane, ps, de))
                    if val is not None:
                        matrix[ps][de] = val
                        tested[ps][de] = True

            _setup_heatmap_ax(axes[ri][ci], matrix, tested, 'YlOrRd', 0, 127,
                              f'{side.upper()}  TX Lane {lane}', 'Avg FOM')
            for ps in range(8):
                for de in range(8):
                    val = lookup.get((side, lane, ps, de))
                    if val is not None:
                        axes[ri][ci].text(de, ps, f'{val:.1f}',
                                          ha='center', va='center', fontsize=8)
                        preset_label = PRESET_LABEL_MAP.get((ps, de))
                        if preset_label:
                            axes[ri][ci].text(de + 0.47, ps + 0.47, preset_label,
                                              ha='right', va='bottom', fontsize=6,
                                              color='#333333', style='italic')

    if include_table:
        table_frac = _TABLE_HEIGHT_IN / fig_h
        plt.tight_layout(rect=[0, table_frac, 1, 1])
        _add_preset_table(fig, fig_h)
    else:
        plt.tight_layout()
    if plot_path is None:
        return fig
    plt.savefig(plot_path, dpi=150, bbox_inches='tight')
    plt.close()
    print(f"Plot saved  -> {plot_path}")


def plot_best_counts(all_rows, power_mode, plot_path, device_info=None, chosen_params=None,
                     include_table=True):
    """
    Save a heatmap showing how many times each (PS, DE) was chosen by the firmware.

    When chosen_params is provided (list from parse_tx_eq_params()), the heatmap
    counts how many times each (PS, DE) was the firmware-selected setting — i.e.
    exactly one winner per iteration per (side, lane).

    When chosen_params is None or empty, falls back to counting all (PS, DE) that
    tied for the highest FOM in each record.

    Parameters
    ----------
    all_rows      : list  Rows from parse_eqtr_text().
    power_mode    : str   Title label.
    plot_path     : str   Destination PNG file path.
    device_info   : dict  Optional device info; shown as subtitle if provided.
    chosen_params : list  Optional output of parse_tx_eq_params(); when supplied,
                          only the firmware-chosen (PS, DE) is counted per iteration.
    """
    from collections import defaultdict
    sides = ['host', 'device']
    lanes = sorted({r['lane'] for r in all_rows})

    if chosen_params:
        # Only count retrain iterations (iteration > 0); exclude the initial-state snapshot
        retrain_params = [p for p in chosen_params if p['iteration'] > 0]
        win_counts = compute_chosen_counts(retrain_params)
        iter_sets = defaultdict(set)
        for p in retrain_params:
            iter_sets[(p['side'], p['lane'])].add(p['iteration'])
        total_records = {k: len(v) for k, v in iter_sets.items()}
        n_retrains = len({p['iteration'] for p in retrain_params})
        title_suffix = f'Best Win Count  ({n_retrains} retrains)'
    else:
        win_counts = compute_best_counts(all_rows)
        record_counts = defaultdict(set)
        for r in all_rows:
            record_counts[(r['side'], r['lane'])].add(r['record_index'])
        total_records = {k: len(v) for k, v in record_counts.items()}
        title_suffix = 'Best FOM Win Count per (PS, DE)'

    fig_h = 4 * len(sides) + (_TABLE_HEIGHT_IN if include_table else 0)
    fig, axes = plt.subplots(len(sides), len(lanes),
                             figsize=(5 * len(lanes), fig_h), squeeze=False)
    subtitle = _device_info_subtitle(device_info)
    title = f'{title_suffix}  —  {power_mode}'
    if subtitle:
        title += f'\n{subtitle}'
    fig.suptitle(title, fontsize=11 if subtitle else 13, fontweight='bold')

    for ri, side in enumerate(sides):
        for ci, lane in enumerate(lanes):
            n_rec = total_records.get((side, lane), 1)
            matrix = np.zeros((8, 8))
            tested = np.zeros((8, 8), dtype=bool)
            for r in all_rows:
                if r['side'] == side and r['lane'] == lane:
                    tested[r['preshoot']][r['deemphasis']] = True
            for ps in range(8):
                for de in range(8):
                    if tested[ps][de]:
                        matrix[ps][de] = win_counts.get((side, lane, ps, de), 0)

            _setup_heatmap_ax(axes[ri][ci], matrix, tested, 'Blues', 0, n_rec,
                              f'{side.upper()}  TX Lane {lane}', 'Win count')
            for ps in range(8):
                for de in range(8):
                    if tested[ps][de]:
                        axes[ri][ci].text(de, ps,
                                          str(int(win_counts.get((side, lane, ps, de), 0))),
                                          ha='center', va='center', fontsize=9, fontweight='bold')
                        preset_label = PRESET_LABEL_MAP.get((ps, de))
                        if preset_label:
                            axes[ri][ci].text(de + 0.47, ps + 0.47, preset_label,
                                              ha='right', va='bottom', fontsize=6,
                                              color='#333333', style='italic')

    if include_table:
        table_frac = _TABLE_HEIGHT_IN / fig_h
        plt.tight_layout(rect=[0, table_frac, 1, 1])
        _add_preset_table(fig, fig_h)
    else:
        plt.tight_layout()
    if plot_path is None:
        return fig
    plt.savefig(plot_path, dpi=150, bbox_inches='tight')
    plt.close()
    print(f"Plot saved  -> {plot_path}")


# Distinct colors for the 8 presets (P0–P7) used in line plots
_PRESET_COLORS = {
    'P0': '#1f77b4',   # blue
    'P1': '#ff7f0e',   # orange
    'P2': '#2ca02c',   # green
    'P3': '#d62728',   # red
    'P4': '#9467bd',   # purple
    'P5': '#8c564b',   # brown
    'P6': '#e377c2',   # pink
    'P7': '#7f7f7f',   # gray
}


def plot_fom_vs_retrain(all_rows, power_mode, plot_path, device_info=None):
    """
    Save a line plot of FOM score vs retrain record index for each of the 8 presets,
    with one subplot per (side, lane).  Only the 8 defined presets are plotted;
    other (PreShoot, DeEmphasis) combinations are ignored.

    The number of lanes is determined automatically from the data.

    Parameters
    ----------
    all_rows    : list  Rows from parse_eqtr_text().
    power_mode  : str   Title label, e.g. 'HS-G6, Rate-B'.
    plot_path   : str   Destination PNG file path.
    device_info : dict  Optional device info; shown as subtitle if provided.
    """
    sides = ['host', 'device']
    lanes = sorted({r['lane'] for r in all_rows})

    n_cols = len(lanes)
    n_rows = len(sides)
    fig, axes = plt.subplots(n_rows, n_cols,
                             figsize=(6 * n_cols, 4 * n_rows), squeeze=False)

    subtitle = _device_info_subtitle(device_info)
    title = f'Preset FOM vs Retrain Record  —  {power_mode}'
    if subtitle:
        title += f'\n{subtitle}'
    fig.suptitle(title, fontsize=11 if subtitle else 13, fontweight='bold')

    # Build a sorted list of presets in label order (P0 … P7)
    preset_items = sorted(PRESET_LABEL_MAP.items(), key=lambda kv: kv[1])

    for ri, side in enumerate(sides):
        for ci, lane in enumerate(lanes):
            ax = axes[ri][ci]
            ax.set_title(f'{side.upper()}  TX Lane {lane}', fontsize=10)
            ax.set_xlabel('Retrain #')
            ax.set_ylabel('FOM Score')
            ax.set_ylim(0, 127)
            ax.grid(True, alpha=0.3)

            any_data = False
            for (ps, de), label in preset_items:
                pts = sorted(
                    [(r['record_index'], r['fom']) for r in all_rows
                     if r['side'] == side and r['lane'] == lane
                     and r['preshoot'] == ps and r['deemphasis'] == de],
                    key=lambda x: x[0]
                )
                if not pts:
                    continue
                xs, ys = zip(*pts)
                ax.plot(xs, ys,
                        marker='o', markersize=2, linewidth=0.8,
                        color=_PRESET_COLORS[label], label=label)
                any_data = True

            if any_data:
                ax.legend(loc='lower right', fontsize=7, ncol=2,
                          framealpha=0.8, title='Preset', title_fontsize=7)

    plt.tight_layout()
    if plot_path is None:
        return fig
    plt.savefig(plot_path, dpi=150, bbox_inches='tight')
    plt.close()
    print(f"Plot saved  -> {plot_path}")


def _fig_to_array(fig):
    """Render a matplotlib Figure to a numpy RGBA array via an in-memory PNG buffer."""
    buf = io.BytesIO()
    fig.savefig(buf, format='png', dpi=150, bbox_inches='tight')
    buf.seek(0)
    arr = plt.imread(buf)
    buf.close()
    plt.close(fig)
    return arr


def plot_combined_report(avg_rows, all_rows, power_mode, plot_path,
                         device_info=None, chosen_params=None):
    """
    Save a single PNG combining all three standard plots stacked vertically.
    Layout (top to bottom):
      0. Device / platform info header  (once, at the very top)
      1. Averaged FOM heatmap           (plot name only, no repeated device info)
      2. Best FOM win-count heatmap     (plot name only)
      3. Preset FOM vs Retrain          (plot name only)
      4. TX EQ preset reference table   (one copy, centered, at the bottom)

    Parameters
    ----------
    avg_rows      : list  Output of compute_averages().
    all_rows      : list  Rows from parse_eqtr_text().
    power_mode    : str   Title label, e.g. 'HS-G6, Rate-B'.
    plot_path     : str   Destination PNG file path.
    device_info   : dict  Optional device info; shown once in the header.
    chosen_params : list  Optional output of parse_tx_eq_params(); passed to
                          plot_best_counts().
    """
    _dpi = 150

    # Render each section without device info (shown once in the header)
    # and without the preset table (shown once at the bottom)
    fig1 = plot_averaged_fom(avg_rows, power_mode, plot_path=None,
                             device_info=None, include_table=False)
    fig2 = plot_best_counts(all_rows, power_mode, plot_path=None,
                            device_info=None, chosen_params=chosen_params,
                            include_table=False)
    fig3 = plot_fom_vs_retrain(all_rows, power_mode, plot_path=None, device_info=None)

    arr1 = _fig_to_array(fig1)
    arr2 = _fig_to_array(fig2)
    arr3 = _fig_to_array(fig3)

    target_w = max(arr1.shape[1], arr2.shape[1], arr3.shape[1])

    def _pad_right(arr, w):
        """Extend array to width w by appending white columns on the right."""
        if arr.shape[1] >= w:
            return arr
        pad = np.ones((arr.shape[0], w - arr.shape[1], arr.shape[2]), dtype=arr.dtype)
        return np.concatenate([arr, pad], axis=1)

    def _pad_centered(arr, w):
        """Extend array to width w by adding equal white columns on both sides."""
        if arr.shape[1] >= w:
            return arr
        total = w - arr.shape[1]
        left_n = total // 2
        right_n = total - left_n
        left  = np.ones((arr.shape[0], left_n,  arr.shape[2]), dtype=arr.dtype)
        right = np.ones((arr.shape[0], right_n, arr.shape[2]), dtype=arr.dtype)
        return np.concatenate([left, arr, right], axis=1)

    sections = []

    # ── Device / platform info header ──────────────────────────────────────
    subtitle = _device_info_subtitle(device_info) if device_info else ''
    if subtitle:
        fig_hdr = plt.figure(figsize=(target_w / _dpi, 0.45))
        fig_hdr.patch.set_facecolor('white')
        fig_hdr.text(0.5, 0.5, subtitle,
                     ha='center', va='center', fontsize=11, fontweight='bold',
                     transform=fig_hdr.transFigure)
        arr_hdr = _fig_to_array(fig_hdr)
        sections.append(arr_hdr)

    # ── Three plot sections (centered within the combined width) ───────────
    sections.append(arr1)
    sections.append(arr2)
    sections.append(arr3)

    # ── Preset reference table (centered at the bottom) ────────────────────
    fig_tbl = plt.figure(figsize=(target_w / _dpi, _TABLE_HEIGHT_IN))
    fig_tbl.patch.set_facecolor('white')
    ax_tbl = fig_tbl.add_axes([0.1, 0.05, 0.8, 0.90])
    ax_tbl.axis('off')
    col_labels = ['Preset #', 'PreShoot (dB)', 'DeEmphasis (dB)']
    table_data = [[p[0], f'{p[1]:.1f}', f'{p[2]:.1f}'] for p in PRESET_TABLE]
    tbl = ax_tbl.table(cellText=table_data, colLabels=col_labels,
                       loc='center', cellLoc='center')
    tbl.auto_set_font_size(False)
    tbl.set_fontsize(8)
    tbl.scale(1, 1.15)
    for col_idx in range(len(col_labels)):
        tbl[0, col_idx].set_facecolor('#4472C4')
        tbl[0, col_idx].set_text_props(color='white', fontweight='bold')
    for row_idx in range(1, len(table_data) + 1):
        bg = '#DCE6F1' if row_idx % 2 == 0 else 'white'
        for col_idx in range(len(col_labels)):
            tbl[row_idx, col_idx].set_facecolor(bg)
    arr_tbl = _fig_to_array(fig_tbl)
    sections.append(arr_tbl)

    # Recompute the true target width from all rendered sections, then pad each
    # section to that width before stacking.  bbox_inches='tight' in
    # _fig_to_array can produce pixel widths that differ slightly from the
    # initial target_w estimate, so we must reconcile after the fact.
    final_w = max(s.shape[1] for s in sections)
    sections = [_pad_centered(s, final_w) for s in sections]
    combined = np.concatenate(sections, axis=0)

    combined = np.concatenate(sections, axis=0)
    plt.imsave(plot_path, combined)
    print(f"Combined report saved -> {plot_path}")


def generate_outputs(all_rows, power_mode, out_dir, device_info=None, chosen_params=None):
    """
    Generate all standard outputs (CSV report + combined PNG) for a set of rows.

    The combined PNG stacks all three plots (averaged FOM heatmap, best win-count
    heatmap, and FOM vs retrain line plot) into a single shareable image.

    Parameters
    ----------
    all_rows      : list  Rows from parse_eqtr_text().
    power_mode    : str   e.g. 'HS-G6, Rate-B'
    out_dir       : str   Directory where files are written.
    device_info   : dict  Optional device info; passed through to plot functions.
    chosen_params : list  Optional output of parse_tx_eq_params(); passed to
                          plot_best_counts() to show firmware-chosen winners only.
    """
    stem = power_mode_to_stem(power_mode) if power_mode else 'unknown'
    ts = _timestamp()
    write_csv_report(all_rows, os.path.join(out_dir, f'tx_eqtr_fom_report_{stem}_{ts}.csv'))
    avg_rows = compute_averages(all_rows)
    plot_combined_report(
        avg_rows, all_rows, power_mode,
        os.path.join(out_dir, f'tx_eqtr_combined_report_{stem}_{ts}.png'),
        device_info=device_info, chosen_params=chosen_params,
    )


# ---------------------------------------------------------------------------
# High-level API (recommended entry points for external callers)
# ---------------------------------------------------------------------------

def _sort_rows(all_rows):
    side_order = {'host': 0, 'device': 1}
    all_rows.sort(key=lambda r: (
        r['record_index'],
        side_order.get(r['side'], 9),
        r['lane'], r['preshoot'], r['deemphasis'],
    ))


def analyze(log_files=None, adb=False, gear=6, serial=None,
            retrain=0, retrain_interval=0.0,
            collect_only=False, out_dir=None):
    """
    Single unified entry point — covers all operating modes with one call.

    Parameters
    ----------
    log_files        : str or list of str  Log file(s) to parse (Mode 1).
    adb              : bool                Read live records via ADB (Mode 2/3).
    gear             : int                 HS gear 1–6 for ADB (default 6).
    serial           : str                 ADB device serial (optional).
    retrain          : int                 Number of retrain iterations (Mode 4).
                                           Implies adb=True.
    retrain_interval : float               Extra seconds between retrain iterations.
    collect_only     : bool                Save raw log/stats only, skip parse/plot.
    out_dir          : str                 Output directory (default: cwd or log dir).

    Returns
    -------
    dict with keys:
        'rows'       : list   — parsed FOM rows (empty if collect_only=True)
        'power_mode' : str    — detected power mode
        'raw_log'    : str    — path to saved raw log (ADB/retrain modes only)
        'stats'      : str    — path to saved stats report (retrain mode only)

    Raises
    ------
    RetrainError  If a retrain iteration fails (partial data already saved).

    Examples
    --------
    >>> import Linux_UFS_TX_EQTR_analyzer as eqtr

    # Parse a log file
    >>> eqtr.analyze(log_files='tx_eqtr_log.txt')

    # Parse multiple files
    >>> eqtr.analyze(log_files=['run1.txt', 'run2.txt'], out_dir='/tmp')

    # Read live from device
    >>> eqtr.analyze(adb=True, gear=6)

    # Collect raw log only (no parse/plot)
    >>> eqtr.analyze(adb=True, gear=6, collect_only=True)

    # Retrain 10 times and generate report
    >>> eqtr.analyze(retrain=10, gear=6)

    # Retrain with 5s pause between iterations, collect only
    >>> eqtr.analyze(retrain=20, gear=6, retrain_interval=5.0, collect_only=True)
    """
    result = {'rows': [], 'power_mode': '', 'raw_log': '', 'stats': ''}

    if retrain > 0:
        rows, power_mode, raw_log, stats = run_retrain(
            gear=gear, iterations=retrain, serial=serial,
            inter_iteration_delay=retrain_interval,
            out_dir=out_dir or os.getcwd(),
            collect_only=collect_only,
        )
        result.update(rows=rows, power_mode=power_mode, raw_log=raw_log, stats=stats)

    elif adb:
        rows, power_mode, raw_log = run_from_adb(
            gear=gear, serial=serial,
            out_dir=out_dir or os.getcwd(),
            collect_only=collect_only,
        )
        result.update(rows=rows, power_mode=power_mode, raw_log=raw_log)

    elif log_files:
        files = [log_files] if isinstance(log_files, str) else log_files
        rows, power_mode = run_from_files(
            files,
            out_dir=out_dir,
        )
        result.update(rows=rows, power_mode=power_mode)

    else:
        raise ValueError("Provide log_files, adb=True, or retrain=N.")

    return result


def run_from_files(log_files, out_dir=None):
    """
    Parse one or more TX EQTR log files and generate CSV + plots.

    Parameters
    ----------
    log_files : str or list of str  Path(s) to log file(s).
    out_dir   : str                 Output directory (default: directory of first file).

    Returns
    -------
    (all_rows, power_mode)
        all_rows   : list  All parsed FOM rows.
        power_mode : str   Detected power mode string.

    Example
    -------
    >>> import Linux_UFS_TX_EQTR_analyzer as eqtr
    >>> rows, pm = eqtr.run_from_files('tx_eqtr_log.txt')
    >>> rows, pm = eqtr.run_from_files(['run1.txt', 'run2.txt'], out_dir='/tmp/results')
    """
    if isinstance(log_files, str):
        log_files = [log_files]

    if out_dir is None:
        out_dir = os.path.dirname(os.path.abspath(log_files[0]))

    all_rows = []
    power_mode = ''
    for path in log_files:
        rows, pm = parse_log_file(path)
        print(f"Parsed {len(rows)} entries from: {os.path.basename(path)}")
        all_rows.extend(rows)
        if not power_mode and pm:
            power_mode = pm

    # Extract device info and firmware-chosen TX EQ params from first file
    with open(log_files[0], 'r', encoding='utf-8', errors='replace') as f:
        first_text = f.read()
    device_info = parse_device_info_from_text(first_text)
    chosen_params = parse_tx_eq_params(first_text)

    if all_rows:
        _sort_rows(all_rows)
        generate_outputs(all_rows, power_mode, out_dir,
                         device_info=device_info, chosen_params=chosen_params)

    return all_rows, power_mode


def run_from_adb(gear, serial=None, out_dir=None, collect_only=False):
    """
    Read live TX EQTR records from a connected Android device via ADB.

    Parameters
    ----------
    gear         : int   HS gear number (1–6).
    serial       : str   ADB device serial (optional).
    out_dir      : str   Output directory (default: current working directory).
    collect_only : bool  If True, save raw log and return without generating outputs.

    Returns
    -------
    (all_rows, power_mode, raw_log_path)
        all_rows     : list  Parsed rows (empty if collect_only=True).
        power_mode   : str   Detected power mode ('' if collect_only=True).
        raw_log_path : str   Path to the saved raw log file.

    Raises
    ------
    RuntimeError  If ADB fails.

    Example
    -------
    >>> import Linux_UFS_TX_EQTR_analyzer as eqtr
    >>> rows, pm, log = eqtr.run_from_adb(gear=6)
    >>> rows, pm, log = eqtr.run_from_adb(gear=6, serial='1A2B3C4D', out_dir='/tmp')
    """
    if out_dir is None:
        out_dir = os.getcwd()

    print("Collecting device info ...")
    device_info = adb_collect_device_info(serial=serial)

    print("Reading TX EQ params ...")
    tx_eq_text = adb_read_tx_eq_params(gear, serial=serial)
    eqtr_text = adb_read_eqtr_records(gear, serial=serial)

    raw_log_path = os.path.join(out_dir, f'tx_eqtr_adb_gear{gear}_{_timestamp()}_raw.txt')
    with open(raw_log_path, 'w', encoding='utf-8') as f:
        f.write(format_device_info_block(device_info))
        f.write(tx_eq_text)
        f.write(eqtr_text)
    print(f"Raw log saved -> {raw_log_path}")

    if collect_only:
        return [], '', raw_log_path

    rows, power_mode = parse_eqtr_text(eqtr_text, source=f'adb_gear{gear}')
    print(f"Parsed {len(rows)} entries from ADB (gear {gear})")
    chosen_params = parse_tx_eq_params(tx_eq_text)
    if rows:
        _sort_rows(rows)
        generate_outputs(rows, power_mode, out_dir,
                         device_info=device_info, chosen_params=chosen_params)

    return rows, power_mode, raw_log_path


def run_retrain(gear, iterations, serial=None, inter_iteration_delay=0.0,
                out_dir=None, collect_only=False):
    """
    Trigger TX EQ retraining N times via ADB, collect EQTR records and error
    stats after each iteration, and optionally generate outputs.

    Parameters
    ----------
    gear                   : int    HS gear number (1–6).
    iterations             : int    Number of retrain cycles.
    serial                 : str    ADB device serial (optional).
    inter_iteration_delay  : float  Extra seconds between iterations (default 0).
    out_dir                : str    Output directory (default: current working directory).
    collect_only           : bool   If True, save raw log/stats and return without
                                    generating CSV/plots.

    Returns
    -------
    (all_rows, power_mode, raw_log_path, stats_path)
        all_rows     : list  Parsed rows (empty if collect_only=True).
        power_mode   : str   Detected power mode.
        raw_log_path : str   Path to saved raw EQTR log.
        stats_path   : str   Path to saved stats report ('' if no stats collected).

    Raises
    ------
    RetrainError  If a retrain iteration fails. Partial data is saved before raising.

    Example
    -------
    >>> import Linux_UFS_TX_EQTR_analyzer as eqtr
    >>> rows, pm, log, stats = eqtr.run_retrain(gear=6, iterations=10)
    >>> rows, pm, log, stats = eqtr.run_retrain(
    ...     gear=6, iterations=20, serial='1A2B3C4D',
    ...     inter_iteration_delay=5.0, out_dir='/tmp/results')
    """
    if out_dir is None:
        out_dir = os.getcwd()

    print("Collecting device info ...")
    device_info = adb_collect_device_info(serial=serial)

    ts = _timestamp()
    raw_log_name = f'tx_eqtr_adb_gear{gear}_retrain{iterations}_{ts}_raw.txt'
    stats_path = ''

    try:
        eqtr_text, stats_list = adb_retrain_and_collect(
            gear, iterations, serial=serial,
            inter_iteration_delay=inter_iteration_delay)

    except RetrainError as e:
        completed = e.iteration - 1
        print(f"\nERROR: {e}")
        print(f"  Completed {completed} of {iterations} iteration(s) before failure.")
        eqtr_text  = e.eqtr_text
        stats_list = e.stats_list
        raw_log_name = (f'tx_eqtr_adb_gear{gear}_retrain'
                        f'{iterations}_partial{completed}_{ts}_raw.txt')

        raw_log_path = os.path.join(out_dir, raw_log_name)
        if eqtr_text.strip():
            with open(raw_log_path, 'w', encoding='utf-8') as f:
                f.write(format_device_info_block(device_info))
                f.write(eqtr_text)
            print(f"Raw log saved -> {raw_log_path}")
        if stats_list:
            stats_path = raw_log_path.replace('_raw.txt', '_stats.txt')
            write_stats_report(stats_list, stats_path)

        print("Retrain failed — stopping. Partial data saved above.")
        raise   # re-raise so the caller knows it failed

    # Success path
    raw_log_path = os.path.join(out_dir, raw_log_name)
    with open(raw_log_path, 'w', encoding='utf-8') as f:
        f.write(format_device_info_block(device_info))
        f.write(eqtr_text)
    print(f"Raw log saved -> {raw_log_path}")

    if stats_list:
        stats_path = raw_log_path.replace('_raw.txt', '_stats.txt')
        write_stats_report(stats_list, stats_path)

    if collect_only:
        return [], '', raw_log_path, stats_path

    rows, power_mode = parse_eqtr_text(eqtr_text, source=f'adb_gear{gear}')
    print(f"Parsed {len(rows)} entries from ADB retrain (gear {gear})")
    chosen_params = parse_tx_eq_params(eqtr_text)
    if rows:
        _sort_rows(rows)
        generate_outputs(rows, power_mode, out_dir,
                         device_info=device_info, chosen_params=chosen_params)

    return rows, power_mode, raw_log_path, stats_path


# ---------------------------------------------------------------------------
# CLI entry point
# ---------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(
        description='UFS TX EQTR log analyzer — parse log files or read live from device via ADB')

    parser.add_argument('log_files', nargs='*',
                        help='TX EQTR log file(s) to parse')
    parser.add_argument('--adb', action='store_true',
                        help='Read TX EQTR records from a live Android device via ADB')
    parser.add_argument('--gear', type=int, default=6, choices=range(1, 7), metavar='N',
                        help='Target HS gear (1-6) to read via ADB (default: 6)')
    parser.add_argument('--serial', default=None,
                        help='ADB device serial number (for multi-device setups)')
    parser.add_argument('--collect-only', action='store_true',
                        help='(ADB mode) Save raw log to file and exit — do not parse or plot')
    parser.add_argument('--retrain-tx-eq', type=int, default=0, metavar='N',
                        help='(ADB mode) Trigger TX EQ retraining N times, collecting records after each iteration')
    parser.add_argument('--retrain-interval', type=float, default=0.0, metavar='SEC',
                        help='(ADB retrain mode) Extra delay in seconds between iterations (default: 0)')
    parser.add_argument('--outdir', default=None,
                        help='Output directory for report and plots (default: script directory)')

    args = parser.parse_args()

    script_dir = os.path.dirname(os.path.abspath(__file__))
    out_dir = args.outdir if args.outdir else script_dir

    # --- Retrain mode ---
    if args.retrain_tx_eq > 0:
        try:
            run_retrain(
                gear=args.gear,
                iterations=args.retrain_tx_eq,
                serial=args.serial,
                inter_iteration_delay=args.retrain_interval,
                out_dir=out_dir,
                collect_only=args.collect_only,
            )
        except RetrainError:
            sys.exit(1)
        return

    # --- ADB single-read mode ---
    if args.adb:
        try:
            run_from_adb(
                gear=args.gear,
                serial=args.serial,
                out_dir=out_dir,
                collect_only=args.collect_only,
            )
        except Exception as e:
            print(f"ERROR (ADB): {e}")
            sys.exit(1)
        return

    # --- File mode ---
    log_files = args.log_files
    if not log_files:
        log_files = [os.path.join(script_dir, 'tx_eqtr_log_simple.txt')]

    existing = [p for p in log_files if os.path.isfile(p)]
    for p in log_files:
        if not os.path.isfile(p):
            print(f"WARNING: File not found, skipping: {p}")

    if existing:
        run_from_files(existing, out_dir=out_dir)
    else:
        print("No data parsed.")


if __name__ == '__main__':
    main()
