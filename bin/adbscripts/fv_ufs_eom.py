import sys
import basetest
import logging
from adbdevice.adbdevice import Adb
import fv_framework
import time
import datetime
import os
import traceback
import shutil
import threading

class ThreadLogFilter(logging.Filter):
    def __init__(self, thread_id):
        self.target_thread_id = thread_id

    def filter(self, record):
        if record.thread == self.target_thread_id and record.levelno == logging.DEBUG:
            return False
        return True

class DeviceAliveKeeper:
    def __init__(self, adb):
        self.adb = adb
        self.stop_event = threading.Event()
        self.thread = None
        self.thread_running = True

    def start_thread(self):
        if self.thread is None or not self.thread.is_alive():
            self.stop_event.clear()
            self.thread = threading.Thread(target=self.keep_alive_loop, daemon=True)
            self.thread.start()
            logging.info("Device alive keeper thread started")

    def stop_thread(self):
        if self.thread and self.thread.is_alive():
            self.stop_event.set()
            self.thread.join(timeout=5)
            logging.info("Device alive keeper thread stopped")

    def keep_alive_loop(self):
        current_thread_id = threading.get_ident()
        log_filter = ThreadLogFilter(current_thread_id)
        logging.getLogger().addFilter(log_filter)

        try:
            while not self.stop_event.is_set():
                try:
                    res, out = self.adb.shell('cat /dev/block/sda > /dev/null')
                    if res != 0:
                        logging.error("Device alive keeper thread exiting due to access failure")
                        self.thread_running = False
                        return

                except Exception as e:
                    logging.error("Device alive keeper thread exiting due to exception")
                    self.thread_running = False
                    return
        finally:
            logging.getLogger().removeFilter(log_filter)


def setup_eom_environment(adb, test_dir, eom_test):
    clkscale_paths = [
        "/sys/devices/platform/soc/1d84000.ufshc/clkscale_enable",
        "/sys/devices/platform/devices/4804000.ufshc/clkscale_enable",
        "/sys/bus/platform/devices/ufshcd0/clkscale_enable"
    ]
    clkgate_paths = [
        "/sys/devices/platform/soc/1d84000.ufshc/clkgate_enable",
        "/sys/devices/platform/devices/4804000.ufshc/clkgate_enable",
        "/sys/bus/platform/devices/ufshcd0/clkgate_enable"
    ]
    ah8_paths = [
        "/sys/devices/platform/soc/1d84000.ufshc/auto_hibern8",
        "/sys/devices/platform/devices/4804000.ufshc/auto_hibern8",
        "/sys/bus/platform/devices/ufshcd0/auto_hibern8"
    ]
    suspend_paths = [
        "/sys/bus/scsi/devices/0:0:0:0/power/control"
    ]

    # Clean the old EOM output file if they exist.
    if os.path.exists('./eom_out'):
        shutil.rmtree('eom_out')
    res, out = adb.shell('cd {0}; rm -rf eom_out'.format(test_dir))
    if res == 0:
        logging.info("Cleaned the EOM output file in the test target.")

    find_valid_node = False
    for clkscale_node in clkscale_paths:
        res, out = adb.shell('cat {0}'.format(clkscale_node))
        if res == 0 and 'No such file' not in out:
            adb.shell('echo 0 > {0}'.format(clkscale_node))
            find_valid_node = True
            break
            
    if find_valid_node == False:
        logging.info("No valid clkscale system node found.")

    find_valid_node = False
    for clkgate_node in clkgate_paths:
        res, out = adb.shell('cat {0}'.format(clkgate_node))
        if res == 0 and 'No such file' not in out:
            adb.shell('echo 0 > {0}'.format(clkgate_node))
            find_valid_node = True
            break

    if find_valid_node == False:
        logging.info("No valid clkgate system node found.")

    find_valid_node = False
    for suspend_node in suspend_paths:
        res, out = adb.shell('cat {0}'.format(suspend_node))
        if res == 0 and 'No such file' not in out:
            adb.shell('echo on > {0}'.format(suspend_node))
            find_valid_node = True
            break

    if find_valid_node == False:
        logging.info("No valid suspend system node found.")

    find_valid_node = False
    for ah8_node in ah8_paths:
        res, out = adb.shell('cat {0}'.format(ah8_node))
        if res == 0:
            adb.shell('echo 0 > {0}'.format(ah8_node))
            find_valid_node = True
            break
        else:
            if 'Operation not supported' in out:
                eom_test.ah8_disable_fail = True
                # Start device alive keeper thread to keep UFS device in active(non-ah8) state
                # when auto_hibern8 sysfs nodes without write permission.
                eom_test.device_alive_keeper.start_thread()
                logging.info("Auto_hibern8 sysfs node has no write permission.")
                break

    if find_valid_node == False:
        logging.info("No valid auto_hibern8 sysfs node found.")

    script_path = os.path.dirname(os.path.realpath(__file__))
    eom_path = '{0}/../tools/ufseom/ufseom'.format(script_path)
    adb.push(eom_path, test_dir)
    adb.shell('chmod a+x {0}/ufseom'.format(test_dir))

class FVEOMtest(basetest.BaseTest):

    def __init__(self, fv):
        self.adb = fv.adb
        self.fv = fv
        self.ah8_disable_fail = False
        self.device_alive_keeper = DeviceAliveKeeper(fv.adb)
        res, self.build_type = self.adb.get_buildtype()
        if (self.build_type != 'LC'):
            self.test_dir = '/data/fv_test'
        else:
            self.test_dir = '/mnt/stateful_partition/fv_test'
        
        self.device_type = self.adb.get_bootdevice_type()
        self.outdir = fv.outdir
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = "FAIL"
        res.version = '1.0'
        res.description = 'Plot the eye diagram for the UFS host side and device side'
        res.id_str = '12'
        res.result_id = '12.1'
        res.units = 'Runs'
        res.minimum = str(1)
        res.maximum = ''
        res.value = 0
        res.stdev = 0
        res.num_samples = 0
        res.duration_sec = 0
        result = [res]
        self.results = result

    def run(self):
        adb = self.adb
        adb.root()
        self.results[0].test_ran = 1
        start_time = datetime.datetime.now()

        try:
            adb.exception_on_command(False)
            self.fv_eom_test(self.test_dir)
        except Exception:
            self.results[0].status = 'FAIL'
            tb = traceback.format_exc()
            logging.error(tb)
            logging.error("Error while running EOM test suite")
        finally:
            # Ensure device alive keeper thread is stopped when test ends or fails
            adb.exception_on_command(True)
            if self.ah8_disable_fail:
                self.device_alive_keeper.stop_thread()

        end_time = datetime.datetime.now()
        total_time = end_time - start_time;
        self.results[0].duration_sec = total_time.total_seconds()

    def fv_eom_test(self, test_dir):
        eom_local_support = True
        eom_peer_support = True
        adb = self.adb

        # Check whether the eye monitor test is supported
        if self.device_type != 'ufs':
            eom_local_support = False
            eom_peer_support = False
            self.results[0].status = 'SKIP'
            logging.info("Eye monitor test is not supported, device_type:{0}".format(self.device_type))
            return

        blacklisted_chip_names = [
            "SM_CAMANO", "SM_KIMOLOS", "SM8475", "SM_KAILUA", "SM_PALAWAN", "SM_LAMMA",
            "SM_LANAI", "SM8735", "SM7775", "SM7750", "SXR2330P", "X1E80100", "X1P4x100", "Skyros"
        ]
        chip_name = None
        for sysfs_path in ['/sys/devices/soc0/chip_id', '/sys/devices/soc0/chip_name']:
            res, out = adb.shell('cat {0}'.format(sysfs_path))
            if res == 0 and out and 'No such file' not in out:
                chip_name = out.strip()
                logging.info("chip name: '{0}'".format(chip_name))
                break

        if chip_name is not None and chip_name in blacklisted_chip_names:
            eom_local_support = False
            logging.info("Eye monitor test local side is not supported on chip '{0}'".format(chip_name))

        logging.info('Started eye monitor test')
        setup_eom_environment(adb, test_dir, self)
        
        bsg_paths = ["/dev/ufs-bsg0", "/dev/bsg/ufs-bsg0"]
        bsg_path = None
        for path in bsg_paths:
            res, out = adb.shell('ls {0}'.format(path))
            if res == 0 and 'No such file' not in out:
                bsg_path = path
                logging.info("Found valid BSG path: {0}".format(bsg_path))
                break
        if bsg_path is None:
            logging.error("No valid ufs-bsg path found")
            eom_local_support = False
            eom_peer_support = False
            self.results[0].status = 'SKIP'
            return
        
        if self.ah8_disable_fail:
            # Give the device alive keeper thread a moment to initialize
            time.sleep(2)
            # Check if UFS device alive keeper thread failed to start properly
            if not self.device_alive_keeper.thread_running:
                logging.error("Failed to run UFS device alive keeper thread, EOM test cannot continue")
                raise RuntimeError("Failed to run UFS device alive keeper thread")

        if eom_local_support:
            res, out = adb.shell('{0}/ufseom -l --vrange-split -o {0}/ -d {1} -D'.format(test_dir, bsg_path))
            if res == 0 and "EOM Scan Finished" in out:
                logging.info("Eye monitor test on local side is completed.")
            elif "EOM is not supported" in out:
                eom_local_support = False
                logging.info("Eye monitor test on local side is not supported.")
            else:
                logging.error("Error running eye monitor test on local side: {0}".format(out))
                raise RuntimeError

        # '--vrange-split' arguments is only supported on certain vendors for peer side
        peer_vrange_split_vendors = [
            'SAMSUNG',
        ]
        peer_vrange_split = False
        res_vendor, vendor = adb.flash_vendor()
        if res_vendor == 0:
            for vendor_name in peer_vrange_split_vendors:
                if vendor_name in vendor.upper():
                    peer_vrange_split = True
                    break
        logging.info("UFS vendor: '{0}', peer vrange-split: {1}".format(vendor, peer_vrange_split))
        vrange_split_arg = '--vrange-split' if peer_vrange_split else ''
        res, out = adb.shell('{0}/ufseom -p {1} -o {0}/ -d {2} -D'.format(test_dir, vrange_split_arg, bsg_path))
        if res == 0 and "EOM Scan Finished" in out:
            logging.info("Eye monitor test on peer side is completed.")
        elif "EOM is not supported" in out:
            eom_peer_support = False
            logging.info("Eye monitor test on peer side is not supported.")
        else:
            logging.error("Error running eye monitor test on peer side: {0}".format(out))
            raise RuntimeError

        if not eom_local_support and not eom_peer_support:
            self.results[0].status = 'SKIP'
            return

        res,out = adb.shell('cd {0}; mkdir eom_out; mv *.eom *.json eom_out'.format(test_dir))
        if res == 0:
            logging.info("Moved the EOM results to the output directory.")
        else:
            raise RuntimeError("Failed to move EOM results to the output directory")

        res = adb.pull('{0}/eom_out'.format(test_dir), '.')
        if res == 0:
            logging.info("Pulled the EOM output results file.")
        else:
            raise RuntimeError("Failed to pull EoM output file")

        from ufs_eom_plot import ufs_eye_monitor_plot
        plot_inst = ufs_eye_monitor_plot()
        
        res_plot = True
        for filename in os.listdir('./eom_out'):
            if filename.endswith('.eom'):
                res = plot_inst.open_file('./eom_out/' + filename)
                if res == False:
                    res_plot = False
                logging.info("Plotted the eye diagram with file {0}.".format(filename))

        start_time = self.fv.start_time
        start_time_str = start_time.strftime('%Y-%m-%d_%H%M%S')
        
        for filename in os.listdir('.'):
            if filename.endswith('.png'):
                new_filename = "{}_{}_{}.png".format(filename[:-4], self.adb.serial, start_time_str)
                os.rename(filename, new_filename)
                shutil.move(new_filename, self.outdir)

        for filename in os.listdir('./eom_out'):
            if filename.endswith('.json'):
                new_filename = "{}_{}_{}.json".format(filename[:-9], self.adb.serial, start_time_str)
                os.rename('./eom_out/' + filename, new_filename)
                shutil.move(new_filename, self.outdir)
            if filename.endswith('.eom'):
                new_filename = "{}_{}_{}.eom".format(filename[:-4], self.adb.serial, start_time_str)
                os.rename('./eom_out/' + filename, new_filename)
                shutil.move(new_filename, self.outdir)

        if res_plot == True:
            self.results[0].status = 'PASS'
            logging.info("EOM test PASS.")
        else:
            logging.info("EOM test FAIL.")
            raise RuntimeError


if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.DEBUG)
    logging.debug('Started Eye Monitor test')
    fv = fv_framework.FVFrame(Adb())
    test = FVEOMtest(fv)
    test.run()
