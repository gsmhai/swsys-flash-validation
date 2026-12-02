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


def setup_eom_environment(adb, test_dir):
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
        if res == 0 and 'No such file' not in out:
            adb.shell('echo 0 > {0}'.format(ah8_node))
            find_valid_node = True
            break

    if find_valid_node == False:
        logging.info("No valid auto_hibern8 system node found.")

    script_path = os.path.dirname(os.path.realpath(__file__))
    eom_lsufs_path = '{0}/../tools/ufseom/ufseom'.format(script_path)
    adb.push(eom_lsufs_path, test_dir)
    adb.shell('chmod a+x {0}/ufseom'.format(test_dir))

class FVEOMtest(basetest.BaseTest):

    def __init__(self, fv):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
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
            self.fv_eom_test(self.test_dir)
        except:
            self.results[0].status = 'FAIL'
            tb = traceback.format_exc()
            logging.error(tb)
            logging.error("Error while running EOM test suite")

        end_time = datetime.datetime.now()
        total_time = end_time - start_time;
        self.results[0].duration_sec = total_time.total_seconds()

    def fv_eom_test(self, test_dir):
        eom_local_support = True
        eom_peer_support = True
        adb = self.adb

        spec_ver_paths = [
            "/sys/bus/platform/devices/1d84000.ufshc/device_descriptor/specification_version",
            "/sys/bus/platform/devices/4804000.ufshc/device_descriptor/specification_version",
            "/sys/bus/platform/devices/ufshcd0/attributes/device_descriptor/specification_version",
            "/sys/bus/platform/devices/1d84000.ufs/device_descriptor/specification_version",
            "/sys/bus/platform/devices/1d44000.ufs/device_descriptor/specification_version"
        ]
        # The PHY setting of some chips does not support eye monitor feature. These chips need to skip the EOM test.
        no_eom_chip_list = [
            "SM7550", "SM7635", "SM_KIMOLOS", "SM8475", "SM8550", "SM8635", "SM8650",
            "SM8735", "SA8797P", "SM7750", "SXR2330P", "X1E80100", "X1P4x100", "Skyros"
        ]

        res, out = adb.shell('cat /sys/devices/soc0/chip_id')
        if res == 0 and 'No such file' not in out:
            chip_id = out

        # Check whether the eye monitor test is supported
        if (self.build_type == 'LA') and self.device_type == 'ufs':
            find_valid_node = False
            for spec_ver_node in spec_ver_paths:
                res, out = adb.shell('cat {0}'.format(spec_ver_node))
                if res == 0 and 'No such file' not in out:
                    find_valid_node = True
                    break
            if find_valid_node == False:
                spec_ver = '0x0000'
                logging.info("No UFS specification_version node found.")
            else:
                spec_ver = out
                logging.info('UFS specification version: {0}.'.format(spec_ver))

            if spec_ver < '0x0400' or chip_id in no_eom_chip_list:
                eom_local_support = False
                eom_peer_support = False
                self.results[0].status = 'SKIP'
                logging.info('Chip ID: {0}, the eye monitor is not supported.'.format(chip_id))
                return
            else:
                logging.info('Chip ID: {0}, the eye monitor is supported.'.format(chip_id))
        else:
            eom_local_support = False
            eom_peer_support = False
            self.results[0].status = 'SKIP'
            logging.info("Eye monitor test is not supported, build_type:{0}, device_type:{1}".format(self.build_type, self.device_type))
            return

        logging.info('Started eye monitor test')
        adb.exception_on_command(False)
        setup_eom_environment(adb, test_dir)
        adb.exception_on_command(True)
        
        res, out = adb.shell('{0}/ufseom -l -o {0}/ -d /dev/ufs-bsg0 -D'.format(test_dir))
        if res == 0:
            logging.info("Eye monitor test on local side is completed.")
        else:
            if "EOM is not supported" in out:
                eom_local_support = False
                logging.info("Eye monitor test on local side is not supported.")
            else:
                raise RuntimeError
        
        res, out = adb.shell('{0}/ufseom -p -o {0}/ -d /dev/ufs-bsg0 -D'.format(test_dir))
        if res == 0:
            logging.info("Eye monitor test on peer side is completed.")
        else:
            if "EOM is not supported" in out:
                eom_peer_support = False
                logging.info("Eye monitor test on peer side is not supported.")
            else:
                raise RuntimeError

        if not eom_local_support and not eom_peer_support:
            self.results[0].status = 'SKIP'
            return

        res,out = adb.shell('cd {0}; mkdir eom_out; mv *.eom *.json eom_out'.format(test_dir))
        if res == 0:
            logging.info("Moved the EOM results to the output directory.")
        else:
            raise RuntimeError

        res = adb.pull('{0}/eom_out'.format(test_dir), '.')
        if res == 0:
            logging.info("Pulled the EOM output results file.")
        else:
            raise RuntimeError 
        
        # If eye monitor test is supported,Python 3 version is required to plot the eye diagrams.
        if sys.version_info < (3, 9):
            raise RuntimeError("Please install Python 3.9 or a later version.")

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
            if filename.endswith('.jpg'):
                new_filename = "{}_{}_{}.jpg".format(filename[:-4], self.adb.serial, start_time_str)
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

        if not eom_local_support and not eom_peer_support:
            self.results[0].status = 'SKIP'
        else:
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
