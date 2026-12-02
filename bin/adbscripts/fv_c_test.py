import basetest
import logging
import csv
from adbdevice.adbdevice import Adb
import fv_framework
import threading
import time
import os
import re
import traceback
import fv_ufs_eqtr

def fv_c_spawn_func(adb, target_path, flashval_args):
    logging.info("Started thread for Flash Validation C test.")

    res, out = adb.shell ('cd {0} ; {0}/flashval {1}'.format(target_path, flashval_args))

    return res

def fv_c_get_version(adb, target_path):
    logging.info("Started thread for Flash Validation C test.")

    res, out = adb.shell ('cd {0} ; {0}/flashval -V'.format(target_path))

    return out.split("Flash Validation version ", 1)[1].strip()

class FVCtest(basetest.BaseTest):

    def __init__(self, fv, QLI_target = 0, test_path = '/data'):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.QLI_target = QLI_target
        self.test_path = test_path
        res, self.build_type = self.adb.get_buildtype()
        if (self.build_type != 'LC'):
            self.test_dir = "{0}/fv_test".format(self.test_path)
        else:
            self.test_dir = '/mnt/stateful_partition/fv_test'

    def run(self):
        adb = self.adb
        adb.root()

        try:
            self._fv_c_test(self.test_dir)
        except:
            tb = traceback.format_exc()
            logging.error(tb)
            logging.error("Error while running c test suite")

        if len(self.results) == 0:
            res = basetest.BaseResult()
            res.test_ran = 1
            res.status = "FAIL"
            self.results.append(res)

    def _fv_c_test(self, test_dir):
        adb = self.adb
        out_file = 'fv_c_test_result_{0}.csv'.format(adb.serial)

        adb.shell('rm -rf {0}'.format(test_dir))
        adb.shell('mkdir {0}'.format(test_dir))
        fv_path = "{0}/flashval".format(test_dir)
        script_path = os.path.dirname(os.path.realpath(__file__))
        flashval_args = ''
        if (self.build_type == 'LA'):
            res, architecture = adb.getprop('ro.product.cpu.abi')
            binpath = '{0}/../libs/LA/{1}/flashval'.format(script_path, architecture)
            #Temporary workaround. Newer versions of Waipio UFS driver should use
            # the delayed timer by default instead of deferrable
            if 'WAIPIO' in self.fv.metadata.soc_model:
                adb.shell ('echo "delayed" > /sys/devices/platform/soc/1d84000.ufshc/devfreq/1d84000.ufshc/timer')
            temperature = self.fv.metadata.board_temperature
            if temperature.replace('.','',1).isdigit() and float(temperature) > 45:
                logging.info('Skip Write booster test at 45C. Current temp {0}'.format(temperature))
                flashval_args = ' -s 11'.format(binpath)
        else:
            if (self.build_type == 'LC'):
                flashval_args = '-C'
            if (self.QLI_target):
                flashval_args = '-Q'
            if "aarch64" in self.fv.metadata.uname:
                binpath = '{0}/../libs/LE/aarch64/flashval'.format(script_path)
            else:
                binpath = '{0}/../libs/LE/aarch32/flashval'.format(script_path)
        logging.info('binary path at {0}'.format(binpath))
        adb.push(binpath, fv_path)

        logging.info("pushed {0}".format(fv_path))
        if (self.build_type != 'LC'):
            adb.shell('chmod 777 {0}'.format(fv_path))
        else:
            os.system("plink -no-antispoof root@{0} -pw test0000 mount -o remount,exec /mnt/stateful_partition/".format(adb.ip_address))
            os.system("plink -no-antispoof root@{0} -pw test0000 mount -o remount,rw -o exec /mnt/stateful_partition/".format(adb.ip_address))
            os.system("plink -no-antispoof root@{0} -pw test0000 mount -o remount,rw /".format(adb.ip_address))
            os.system("plink -no-antispoof root@{0} -pw test0000 chmod +x {1}".format(adb.ip_address, fv_path))

        lsufs_src = '{0}/../tools/lsufs/lsufs'.format(script_path)
        lsufs_dst = '{0}/lsufs'.format(test_dir)
        adb.push(lsufs_src, lsufs_dst)
        if (self.build_type != 'LC'):
            adb.shell('chmod 777 {0}'.format(lsufs_dst))
        logging.info("pushed lsufs to {0}".format(lsufs_dst))

        if (self.build_type != 'LC') and adb.get_bootdevice_type() == 'ufs':
            if fv_ufs_eqtr.eqtr_is_supported(adb, test_dir):
                fv_ufs_eqtr.eqtr_run_retrain(adb, test_dir)

        # Verify the version running on target matches the host version.
        bin_version = fv_c_get_version(adb, test_dir)
        host_version = self.fv.metadata.process_version
        if not host_version.startswith(bin_version):
            logging.error('C Binary test version different from what is expected, Version on target {0}, host version {1}'.format(bin_version, host_version))
            raise Exception ('C Binary test version different from what is expected, Version on target {0}, host version {1}'.format(bin_version, host_version))
        if host_version != bin_version:
            logging.warning('The host version of flashval {0} is different from target version {1}. This is acceptable in most cases. It may be incorrect if the two versions are far apart'.format(host_version, bin_version))

        if (self.build_type != 'LC') and adb.get_bootdevice_type() == 'ufs':
            adb.exception_on_command(False);
            res, out = adb.shell('cat /sys/bus/scsi/devices/0:0:0:0/power/control')
            if res == 0 and 'on' in out:
                flashval_args = '{0} -s 4'.format(flashval_args)
                logging.info('Flash suspend is not supported, skip Flash suspend test')

            clkgate_paths = ["/sys/devices/platform/soc/1d84000.ufshc/clkgate_enable",
                              "/sys/bus/platform/devices/4804000.ufshc/clkgate_enable",
                              "/sys/bus/platform/devices/1d84000.ufs/clkgate_enable",
                          ]
            for clkgate_node in clkgate_paths:
                res, out = adb.shell('cat {0}'.format(clkgate_node))
                if res == 0 and 'No such file' not in out:
                    if out == '0':
                        flashval_args = '{0} -s 3'.format(flashval_args)
                        logging.info('Clock gate is not supported, skip clock gate test')
                    break

            res, out = adb.shell('find /vendor/bin /system/bin /usr/bin -name qseecom_sample_client -o -name smcinvoke_vendor_client')
            if res ==0:
                if 'qseecom_sample_client' not in out and 'smcinvoke_vendor_client' not in out:
                    flashval_args = '{0} -s 1'.format(flashval_args)
                    logging.info('RPMB is not supported, skip RPMB test')

            if '-s 11' not in flashval_args:
                wb_paths = ["/sys/devices/platform/soc/1d84000.ufshc/flags/wb_flush_during_h8",
                            "/sys/bus/platform/devices/1d84000.ufs/flags/wb_flush_during_h8",
                            "/sys/bus/platform/devices/4804000.ufshc/flags/wb_flush_during_h8"
                        ]
                for wb_node in wb_paths:
                    res, out = adb.shell('cat {0}'.format(wb_node))
                    if res == 0 and 'No such file' not in out:
                        if 'false' in out:
                            flashval_args = '{0} -s 11'.format(flashval_args)
                            logging.info('Write booster is not supported, skip write booster test')
                        break

            crash_paths = ["/sys/devices/platform/soc/1d84000.ufshc/qcom/crash_on_err",
                        "/sys/bus/platform/devices/1d84000.ufs/qcom/crash_on_err",
                        "/sys/bus/platform/devices/4804000.ufshc/qcom/crash_on_err"
                    ]
            for crash_node in crash_paths:
                res, out = adb.shell('cat {0}'.format(crash_node))
                if res == 0 and 'No such file' not in out:
                    adb.shell ('echo 1 > {0}'.format(crash_node))
                    logging.info('Enable crash_on_err, the test device will crash when reporting UFS errors')
                    break
            adb.exception_on_command(True);

        if self.fv.keep_run == True:
            flashval_args = '{0} -k'.format(flashval_args)
        c_thread = threading.Thread(target = fv_c_spawn_func, args = (adb, test_dir, flashval_args, ))
        c_thread.start()

        time.sleep(10)
        result_path = '{0}/fv_test_results.csv'.format(test_dir)
        logging.info('wait for thread for c test to start')
        while c_thread.is_alive():
            try:
                adb.pull(result_path, out_file)
                self._from_file_to_results(out_file)
                self.fv.generate_report()
            except:
                logging.debug("File not yet created")
            logging.info("Wait for 3 minutes, then check for new data.")
            time.sleep(60*3)

        logging.info('Thread ended or ADB Disconnected, check if thread is still running')
        time.sleep(3)

        retry_times = 10
        while True:
            # If it reached here, means the application flashval already
            # ran. Check if it is still running.
            adb.exception_on_command(False)
            ps_out_file = "{0}/ps_out_file.txt".format(test_dir)

            if (self.build_type != 'LC'):
                adb.shell("ps > {}".format(ps_out_file))
                res, out = adb.shell("grep flashval {}".format(ps_out_file))
                not_found = not out or ("flashval" not in out)
                adb.shell("rm -f {}".format(ps_out_file))

            else:
                res, out = adb.run_command_line_LC('ps')
                not_found = ("flashval" not in out)

            if not_found:
                logging.info('Flash validation process not found executing on target, will check {} more.'.format(retry_times))
                retry_times -= 1

                if retry_times == 0:
                    break

                time.sleep(1)
                continue                

            adb.exception_on_command(True)

            try:
                adb.pull(result_path, out_file)

                self._from_file_to_results(out_file)
                self.fv.generate_report()
            except:
                logging.debug("Output results file not found")
            logging.info("Wait for 3 minutes, then check for new data.")
            time.sleep(60*3)

        file_name = '{0}/dmesg_post_flashval{1}.log'.format(self.fv.outdir, self.fv.file_id_str)
        self.adb.dmesg(file_name)

        adb.pull(result_path, out_file)

        self._from_file_to_results(out_file)
        c_thread.join()

        self.fv.generate_report()

    def _from_file_to_results(self, file_path):
        csvfile = open(file_path, 'r')
        csvreader = csv.DictReader(csvfile)
        results = []
        for row in csvreader:
            res = basetest.BaseResult()
            res.version = row['version']
            res.description = row['description']
            res.id_str = row['test_id']
            res.result_id = row['result_id']
            res.units = row['units']
            res.minimum = row['minimum']
            res.maximum = row['maximum']
            res.value = row['value']
            res.stdev = row['stdev']
            res.num_samples = row['num_samples']
            res.test_ran = row['test_ran']
            res.duration_sec = row['duration_sec']
            res.status = row['status']

            results.append(res)

        if len(results) > 0:
            self.results = results


if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.DEBUG)
    fv = fv_framework.FVFrame(Adb())
    test = FVCtest(fv)
    test.run()
