import basetest
import logging
import csv
from adbdevice.adbdevice import Adb
import fv_framework
import threading
import time
import datetime
import re
import os

class FactoryResetTest(basetest.BaseTest):

    def __init__(self, fv, size_mb = 0):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.iterations = 3
        self.verify_path = '/data/test_verify_file_f830a64b.bin'
        self.exepath = '/data/fill_disk'
        self.size_mb = size_mb
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Perform factory reset {0} times after filling the file system'.format(self.iterations)
        res.id_str = 'p1'
        res.result_id = '1.1'
        res.units = 'Iterations'
        res.minimum = str(self.iterations)
        res.maximum = ''
        res.value = 0
        res.stdev = 0
        res.num_samples = 0
        res.test_ran = 0
        res.duration_sec = 0
        single = [res]
        self.results = single

    def run(self):

        self.results[0].test_ran = 1

        start_time = datetime.datetime.now()

        adb = self.adb

        status = 'PASS'
        for i in range(1, self.iterations + 1):

            logging.info('Factory Reset iteration {0}/{1} ({2}%)'.format(i, self.iterations, i * 100 / self.iterations))
            try:
                self.do_single_factory_reset()
            except:
                status = 'FAIL'
                break

            self.results[0].value = i

        end_time = datetime.datetime.now()
        total_time = end_time - start_time;
        self.results[0].duration_sec = total_time.total_seconds()
        self.results[0].status = status

    def do_single_factory_reset(self):
        adb = self.adb

        exepath = self.exepath
        res, architecture = adb.getprop('ro.product.cpu.abi')

        script_path = os.path.dirname(os.path.realpath(__file__))
        adb.push('{0}/../libs/LA/{1}/fill_disk'.format(script_path, architecture), exepath)
        adb.shell('chmod 777 {0}'.format(exepath))

        # fill the file system with random data.
        logging.info('Fill the file system with random data. This may take seveal minutes')
        res, out = adb.shell('time {0} {1} {2}'.format(exepath, self.verify_path, self.size_mb))
        if res != 0:
            logging.error("Failed to grow file {0}".format(self.verify_path))
            raise RuntimeError
#        adb.shell('time dd if=/dev/zero of={0}'.format(self.verify_path))
#        adb.shell('dd if=/dev/urandom of={0}'.format(self.verify_path))
        res,out = adb.shell('ls {0}'.format(self.verify_path))
        if "No such file or directory" in out or res != 0:
            logging.error("File {0} must exist after creation".format(self.verify_path))
            raise RuntimeError

        need_factory_reset = True
        wait_seconds = 60 * 5
        factory_reset_count = 0
        factory_reset_max = 100
        while need_factory_reset:
            if factory_reset_count > factory_reset_max:
                logging.error("Failed to do Factory Data Reset after {0} tries, make sure this feature is working. Two ways: 1. Reset using the UI. 2. run adb shell am broadcast -a  android.intent.action.MASTER_CLEAR".format(factory_reset_max))
                raise RuntimeError

            #Issue the reset
            logging.info('Factory Reset try {0}/{1}'.format(factory_reset_count, factory_reset_max))
            res, out = adb.shell('am broadcast -f 0x01000000 -a  android.intent.action.MASTER_CLEAR')

            start_time = datetime.datetime.now()
            end_time = start_time
            total_time = end_time - start_time;

            #wait for the device to go away.
            adb.exception_on_command(False)
            while True:
                result, out = adb.getprop("ro.boot.bootdevice")
                if ": device " in out and "not found" in out:
                    logging.info('Device not found expected for reboot')
                    need_factory_reset = False
                    break

                end_time = datetime.datetime.now()
                total_time = end_time - start_time;
                if int(total_time.total_seconds()) > wait_seconds:
                    logging.warning('Factory Data Reset command did not take effect, trying again')
                    break
                time.sleep(5)

            adb.exception_on_command(True)

            factory_reset_count = factory_reset_count + 1

        # Wait for 30 minutes after factory reset. We have seen low end
        # devices take more than 10 minutes to boot after factory reset.
        adb.wait_for_ui(max_seconds = 30 * 60)
        adb.mount_quirks()

        adb.exception_on_command(False)
        out = adb.flash_error()
        adb.exception_on_command(True)
        if '1' in out:
            logging.error("Flash error detected during reboot")
            raise RuntimeError

        #the file should no longer exist.
        adb.exception_on_command(False)
        res,out = adb.shell('ls {0}'.format(self.verify_path))
        adb.exception_on_command(True)
        if "No such file or directory" not in out and res == 0:
            logging.error("File {0} must not exist after factory reset".format(self.verify_path))
            raise RuntimeError

class FactoryResetTestSmall(FactoryResetTest):
    def __init__(self, fv, size_mb = 128, iterations = 100):
        super(FactoryResetTestSmall, self).__init__(fv)
        self.size_mb = size_mb
        self.iterations = iterations
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Perform factory reset {0} times after writing {1} Megabytes'.format(self.iterations, size_mb)
        res.id_str = 'p4'
        res.result_id = '4.1'
        res.units = 'Iterations'
        res.minimum = str(self.iterations)
        res.maximum = ''
        res.value = 0
        res.stdev = 0
        res.num_samples = 0
        res.test_ran = 0
        res.duration_sec = 0
        single = [res]
        self.results = single


if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.DEBUG)
    logging.debug('Started reset test')
    fv = fv_framework.FVFrame(Adb())
    test = FactoryResetTestSmall(fv, size_mb = 1, iterations = 1)
    test.run()
    logging.info (str(test))
