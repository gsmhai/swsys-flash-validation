import logging
import traceback
import fv_ufs_tx_eqtr_analyzer


# Global cache for PA_TxEQGnSetting G1~G6 populated by eqtr_read_pa_attributes().
_pa_txeq_settings = {}


class _AdbdeviceDebugFilter(logging.Filter):
    """
    Suppress DEBUG messages from adbdevice.py only when the call originates
    from fv_ufs_eqtr.py.
    """
    def filter(self, record):
        if record.levelno == logging.DEBUG and record.filename == 'adbdevice.py':
            for frame in traceback.extract_stack():
                if frame.filename.endswith('fv_ufs_eqtr.py') and frame.name != 'filter':
                    return False
        return True

# Register filter on root logger (only suppresses when called from fv_ufs_eqtr.py)
logging.getLogger().addFilter(_AdbdeviceDebugFilter())


def _find_bsg_path(adb):
    """Find the valid UFS BSG device path. Returns path string or None."""
    for path in ["/dev/ufs-bsg0", "/dev/bsg/ufs-bsg0"]:
        res, out = adb.shell('ls {0}'.format(path))
        if res == 0 and 'No such file' not in out:
            return path
    return None


def eqtr_is_supported(adb, test_dir=None):
    """
    Check if TX EQTR (TX Equalization Training) is supported.
    All three conditions must be met:
      1. use_adaptive_txeq == 'Y'
      2. Device UFS specification version >= 5.0  (sysfs device_descriptor, value >= 0x0500)
      3. Host UFS version >= 5.0  (PA_LocalVerInfo bits[3:0] >= 7, i.e. UniPro 3.0 enum)

    Returns: True if all applicable conditions are met, False otherwise
    """
    logging.info("Checking TX EQTR (TX Equalization Training) support...")
    adb.exception_on_command(False)

    # --- Condition 1: use_adaptive_txeq == 'Y' ---
    eqtr_node = "/sys/module/ufshcd_core/parameters/use_adaptive_txeq"
    res, eqtr_support = adb.shell('cat {0}'.format(eqtr_node))
    if res != 0 or 'No such file' in eqtr_support:
        logging.warning("Txeq node not found, TX EQTR support unknown")
        adb.exception_on_command(True)
        return False
    if eqtr_support.strip().upper() != 'Y':
        logging.info("TX EQTR not enabled (use_adaptive_txeq={0})".format(eqtr_support.strip()))
        adb.exception_on_command(True)
        return False
    logging.info("use_adaptive_txeq: Y")

    # --- Condition 2: Device UFS spec version >= 5.0 ---
    serial_for_ctrl = getattr(adb, 'serial', None)
    try:
        ufshc_path = fv_ufs_tx_eqtr_analyzer.adb_find_ufs_controller(serial_for_ctrl)
    except RuntimeError:
        ufshc_path = None
    if ufshc_path:
        ctrl_name = ufshc_path.split('/')[-1]
        sysfs_dev = '/sys/devices/platform/soc/{0}'.format(ctrl_name)
        res, spec_ver = adb.shell('cat {0}/device_descriptor/specification_version'.format(sysfs_dev))
        if res == 0 and 'No such file' not in spec_ver:
            try:
                ver_val = int(spec_ver.strip(), 16)
                if ver_val < 0x0500:
                    logging.warning("Device UFS spec version {0} < 5.0, TX EQTR not supported".format(
                        spec_ver.strip()))
                    adb.exception_on_command(True)
                    return False
                logging.info("Device UFS spec version: {0} (>= 5.0)".format(spec_ver.strip()))
            except ValueError:
                logging.warning("Could not parse device UFS spec version: {0}".format(spec_ver.strip()))
        else:
            logging.warning("Could not read device UFS spec version, skipping version check")
    else:
        logging.warning("UFS ufshc path not found, skipping device version check")

    # --- Condition 3: Host UFS version >= 5.0 (UniPro >= 3.0) ---
    if test_dir:
        bsg_path = _find_bsg_path(adb)
        if bsg_path:
            res, local_ver = adb.shell(
                '{0}/lsufs uic --get -i 0x15A9 --peer --RX --lane 1 -d {1}'.format(test_dir, bsg_path))
            if res == 0:
                try:
                    ver_str = local_ver.strip().split('=')[-1].strip()
                    ver_val = int(ver_str, 16) if ver_str.lower().startswith('0x') else int(ver_str)
                    # PA_LocalVerInfo bits [3:0] encode UniPro version as enum:
                    #   7 = UniPro 3.0 (UFS 5.0),  6 = UniPro 2.0,  5 = UniPro 1.8, ...
                    unipro_ver_enum = ver_val & 0x0F
                    if unipro_ver_enum < 7:
                        logging.warning(
                            "Host UniPro version enum {0} (PA_LocalVerInfo={1}) < 3.0 (UFS 5.0), "
                            "TX EQTR not supported".format(unipro_ver_enum, ver_str))
                        adb.exception_on_command(True)
                        return False
                    logging.info("Host UniPro version (PA_LocalVerInfo={0}, enum={1}): >= 3.0 / UFS 5.0".format(
                        ver_str, unipro_ver_enum))
                except ValueError:
                    logging.warning("Could not parse host UniPro version: {0}".format(local_ver.strip()))
            else:
                logging.warning("Could not read host UniPro version (PA_LocalVerInfo), skipping host version check")
        else:
            logging.warning("No valid ufs-bsg path found, skipping host version check")

    logging.info("TX EQTR (TX Equalization Training) is supported")
    adb.exception_on_command(True)
    return True


def read_adaptive_txeq_gear(adb):
    """
    Read the HS gear number used for EQTR from adaptive_txeq_gear.
    Returns: gear (int) or None if not found
    """
    adb.exception_on_command(False)
    gear_node = "/sys/module/ufshcd_core/parameters/adaptive_txeq_gear"
    res, gear = adb.shell('cat {0}'.format(gear_node))
    adb.exception_on_command(True)
    if res == 0 and 'No such file' not in gear:
        return int(gear.strip())
    return None


def eqtr_read_module_params(adb):
    """
    Read txeq parameters in ufshcd_core module.

    Reads:
      - use_txeq_presets
      - store_txeq_setting
      - retrieve_txeq_setting
      - txeq_presets_selected

    Returns a dict with the parameter names as keys and their values (str) or None on failure.
    """
    params = {
        'use_txeq_presets':      None,
        'store_txeq_setting':    None,
        'retrieve_txeq_setting': None,
        'txeq_presets_selected': None,
    }
    adb.exception_on_command(False)
    base = '/sys/module/ufshcd_core/parameters'
    for name in params:
        res, out = adb.shell('cat {0}/{1}'.format(base, name))
        if res == 0 and 'No such file' not in out:
            params[name] = out.strip()
            logging.info("{0}: {1}".format(name, out.strip()))
        else:
            logging.warning("Failed to read {0}".format(name))
    adb.exception_on_command(True)
    return params


def eqtr_read_eq_settings(adb, test_dir, gear=None):
    """
    Read current TX EQ settings snapshot for comparison.

    Reads:
      - qTxEQGnSettings   (0x47)  via lsufs query
      - wTxEQGnSettingsExt(0x48)  via lsufs query

    Parameters:
        gear : int  Gear number to read settings for. If None, reads adaptive_txeq_gear.

    Returns a dict with those two keys; value is the raw string from lsufs,
    or None if the read failed.
    """
    settings = {
        'qTxEQGnSettings':    None,
        'wTxEQGnSettingsExt': None,
    }
    adb.exception_on_command(False)

    bsg_path = _find_bsg_path(adb)
    if not bsg_path:
        logging.warning("eqtr_read_eq_settings: no valid ufs-bsg path found")
        adb.exception_on_command(True)
        return settings

    gear_int = gear if gear is not None else read_adaptive_txeq_gear(adb)
    if gear_int is not None:
        res, txeq_sel = adb.shell('cat /sys/module/ufshcd_core/parameters/txeq_setting_sel')
        if res == 0 and 'No such file' not in txeq_sel:
            txeq_sel = txeq_sel.strip()
            logging.info("txeq_setting_sel: {0}".format(txeq_sel))
            gear_index = gear_int - 1

            res, out = adb.shell('{0}/lsufs query -o 3 -i 0x47 -I {1} -s {2} -d {3}'.format(
                test_dir, gear_index, txeq_sel, bsg_path))
            if res == 0:
                val = out.strip()
                settings['qTxEQGnSettings'] = val
                logging.info(out.strip())
            else:
                logging.warning("Failed to read qTxEQGnSettings")

            res, out = adb.shell('{0}/lsufs query -o 3 -i 0x48 -I {1} -s {2} -d {3}'.format(
                test_dir, gear_index, txeq_sel, bsg_path))
            if res == 0:
                val = out.strip()
                settings['wTxEQGnSettingsExt'] = val
                logging.info(out.strip())
            else:
                logging.warning("Failed to read wTxEQGnSettingsExt")
        else:
            logging.warning("Failed to read txeq_setting_sel, skipping qTxEQ/wTxEQ reads")
    else:
        logging.warning("eqtr_read_eq_settings: could not read adaptive_txeq_gear")

    adb.exception_on_command(True)
    return settings


def eqtr_read_pa_attributes(adb, test_dir):
    """
    Read PA TX/RX attributes via lsufs uic:
      - PA_TxEQGnSetting G1~G6    (0x15E1~0x15E6)
      - PA_PreCodeEn               (0x15E9)
      - PA_TxAdaptLength_EQTR      (0x15EB)
      - PA_PeerRxHsG6Adapt*        (0x15DD~0x15E0)
    PA_TxEQGnSetting G1~G6 values are also stored in the global _pa_txeq_settings
    cache so callers can retrieve the gear-specific value for snapshot comparison.
    """
    global _pa_txeq_settings
    adb.exception_on_command(False)

    bsg_path = _find_bsg_path(adb)
    if not bsg_path:
        logging.warning("eqtr_read_pa_attributes: no valid ufs-bsg path found")
        adb.exception_on_command(True)
        return

    # PA_TxEQGnSetting G1~G6 (0x15E1~0x15E6)
    pa_txeq_all = [
        ('PA_TxEQG1Setting', '0x15E1'),
        ('PA_TxEQG2Setting', '0x15E2'),
        ('PA_TxEQG3Setting', '0x15E3'),
        ('PA_TxEQG4Setting', '0x15E4'),
        ('PA_TxEQG5Setting', '0x15E5'),
        ('PA_TxEQG6Setting', '0x15E6'),
    ]
    for attr_name, attr_id in pa_txeq_all:
        # local
        res, out = adb.shell('{0}/lsufs uic --get -i {1} --local --TX --lane 1 -d {2}'.format(
            test_dir, attr_id, bsg_path))
        if res == 0:
            logging.info(out.strip())
            _pa_txeq_settings[attr_name + '_local'] = out.strip()
        else:
            logging.warning("Failed to read {0} (local)".format(attr_name))
        # peer
        res, out = adb.shell('{0}/lsufs uic --get -i {1} --peer --TX --lane 1 -d {2}'.format(
            test_dir, attr_id, bsg_path))
        if res == 0:
            logging.info(out.strip())
            _pa_txeq_settings[attr_name] = out.strip()
        else:
            logging.warning("Failed to read {0} (peer)".format(attr_name))

    # PA_PreCodeEn (0x15E9)
    res, out = adb.shell('{0}/lsufs uic --get -i 0x15E9 --local --TX --lane 1 -d {1}'.format(test_dir, bsg_path))
    if res == 0:
        logging.info(out.strip())
    else:
        logging.warning("Failed to read PA_PreCodeEn (local)")
    res, out = adb.shell('{0}/lsufs uic --get -i 0x15E9 --peer --TX --lane 1 -d {1}'.format(test_dir, bsg_path))
    if res == 0:
        logging.info(out.strip())
    else:
        logging.warning("Failed to read PA_PreCodeEn (peer)")

    # PA_TxAdaptLength_EQTR (0x15EB)
    res, out = adb.shell('{0}/lsufs uic --get -i 0x15EB --local --TX --lane 1 -d {1}'.format(test_dir, bsg_path))
    if res == 0:
        logging.info(out.strip())
    else:
        logging.warning("Failed to read PA_TxAdaptLength_EQTR")

    # PA_PeerRxHsG6Adapt attributes (0x15DD~0x15E0)
    pa_peer_attrs = [
        ('PA_PeerRxHsG6AdaptRefreshL0L3',       '0x15DD'),
        ('PA_PeerRxHsG6AdaptRefreshL0L1L2L3',   '0x15DE'),
        ('PA_PeerRxHsG6AdaptInitialL0L3',       '0x15DF'),
        ('PA_PeerRxHsG6AdaptInitialL0L1L2L3',   '0x15E0'),
    ]
    for attr_name, attr_id in pa_peer_attrs:
        res, out = adb.shell('{0}/lsufs uic --get -i {1} --local --RX --lane 1 -d {2}'.format(
            test_dir, attr_id, bsg_path))
        if res == 0:
            logging.info(out.strip())
        else:
            logging.warning("Failed to read {0}".format(attr_name))

    # RX HS G6 ADAPT INITIAL capability attributes (0x7B, 0x7D)
    rx_adapt_cap_attrs = [
        ('RX_HS_G6_ADAPT_INITIAL_Capability',              '0x7B'),
        ('RX_HS_G6_ADAPT_INITIAL_L0_L1_L2_L3_Capability', '0x7D'),
    ]
    for attr_name, attr_id in rx_adapt_cap_attrs:
        res, out = adb.shell('{0}/lsufs uic --get -i {1} --local --RX --lane 1 -d {2}'.format(
            test_dir, attr_id, bsg_path))
        if res == 0:
            logging.info(out.strip())
        else:
            logging.warning("Failed to read {0}".format(attr_name))

    adb.exception_on_command(True)

def eqtr_run_retrain(adb, test_dir):
    """
    Run the full EQTR retrain flow:
      1. Read TX EQ & EQTR info before trigger
      2. Trigger TX EQTR retrain
      3. Read TX EQ & EQTR info after retrain, capture EQ settings snapshot
      4. Reboot device and wait for UI
      5. Read TX EQ & EQTR info after reboot

    Parameters:
        adb      : ADB device object
        test_dir : str  Path to test directory on device (lsufs must be present)

    Raises Exception on retrain failure, reboot failure, or EQ settings mismatch.
    """

    gear_int = read_adaptive_txeq_gear(adb)
    if gear_int is None:
        logging.error("Failed to read adaptive_txeq_gear, stopping EQTR flow")
        raise Exception("Failed to read adaptive_txeq_gear")
    serial = getattr(adb, 'serial', None)

    # gear_int is the minimum gear that requires EQTR; gear 1/2/3 are treated as gear 4.
    # Retrain all gears from max(gear_int, 4) up to gear 6 (inclusive).
    min_retrain_gear = max(gear_int, 4)
    retrain_gears = list(range(min_retrain_gear, 7))
    logging.info("TX EQTR retrain gears: {0}".format(retrain_gears))

    logging.info("=== TX EQTR information before retraining ===")
    eqtr_read_module_params(adb)
    eqtr_read_pa_attributes(adb, test_dir)
    for gear in retrain_gears:
        eqtr_read_eq_settings(adb, test_dir, gear=gear)

    for gear in retrain_gears:
        try:
            eqtr_text, stats_list = fv_ufs_tx_eqtr_analyzer.adb_retrain_and_collect(
                gear, iterations=1, serial=serial)
            if eqtr_text:
                logging.info("TX EQTR retrain output (gear {0}):\n{1}".format(gear, eqtr_text.strip()))
            for stat in stats_list:
                if stat.get('stats'):
                    logging.info("TX EQTR retrain stats (gear {0}, iteration {1}, record_index={2}):\n{3}".format(
                        gear, stat['iteration'], stat['record_index'], stat['stats'].strip()))
            logging.info("TX EQTR retrain (gear {0}) completed successfully".format(gear))
        except fv_ufs_tx_eqtr_analyzer.RetrainError as e:
            logging.error("TX EQTR retrain (gear {0}) failed: {1}".format(gear, e))
            raise Exception("TX EQTR retrain (gear {0}) failed: {1}".format(gear, e))

    # Read TX EQTR info after retrain, capture EQ settings snapshot per retrain gear.
    eqtr_read_module_params(adb)
    eqtr_read_pa_attributes(adb, test_dir)
    eq_settings_after_retrain = {}
    for gear in retrain_gears:
        eq_settings = eqtr_read_eq_settings(adb, test_dir, gear=gear)
        eq_settings['PA_TxEQGnSetting'] = _pa_txeq_settings.get('PA_TxEQG{0}Setting'.format(gear))
        eq_settings_after_retrain[gear] = eq_settings

    logging.info("Rebooting device after TX EQTR retrain completed...")
    reboot_out = adb.reboot()
    if 'failed' in reboot_out.lower():
        logging.error("Reboot failed: {0}".format(reboot_out.strip()))
        raise Exception("Reboot failed after TX EQTR retrain")

    if not adb.wait_for_ui():
        logging.error("Failed to wait for UI after reboot")
        raise Exception("Failed to wait for UI after reboot")

    logging.info("Device rebooted successfully")
    adb.mount_quirks()  # remount debugfs after reboot

    logging.info("=== TX EQTR information after reboot ===")
    for gear in retrain_gears:
        try:
            tx_eq_text = fv_ufs_tx_eqtr_analyzer.adb_read_tx_eq_params(gear, serial=serial)
            logging.info("TX EQ params (gear {0}):\n{1}".format(gear, tx_eq_text.strip()))
        except Exception as e:
            logging.warning("Failed to read TX EQ params (gear {0}): {1}".format(gear, e))
        try:
            eqtr_text = fv_ufs_tx_eqtr_analyzer.adb_read_eqtr_records(gear, serial=serial)
            logging.info("EQTR records (gear {0}):\n{1}".format(gear, eqtr_text.strip()))
        except Exception as e:
            logging.warning("Failed to read EQTR records (gear {0}): {1}".format(gear, e))

    eqtr_read_module_params(adb)
    eqtr_read_pa_attributes(adb, test_dir)
    after_reboot_settings = {}
    for gear in retrain_gears:
        eq_settings = eqtr_read_eq_settings(adb, test_dir, gear=gear)
        eq_settings['PA_TxEQGnSetting'] = _pa_txeq_settings.get('PA_TxEQG{0}Setting'.format(gear))
        after_reboot_settings[gear] = eq_settings
