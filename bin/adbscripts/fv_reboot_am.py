import basetest
import logging
import csv
from adbdevice.adbdevice import Adb
import fv_framework
import threading
import time
import datetime
import re


class RebootActivityManager(basetest.BaseTest):

    def __init__(self, fv, iterations = 100):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.iterations = iterations
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Reboot the device through Activity Manager command'
        res.id_str = 'p3'
        res.result_id = '3.1'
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
        #Get the power button device.
        self.results[0].test_ran = 1

        start_time = datetime.datetime.now()

        adb = self.adb

        status = 'PASS'
        for i in range(1, self.iterations + 1):
            try:
                logging.info('Reboot AM iteration {0}/{1} ({2}%)'.format(i, self.iterations, i * 100 / self.iterations))
                self.do_single_reboot()
            except:
                status = 'FAIL'
                break

            self.results[0].value = i

        end_time = datetime.datetime.now()
        total_time = end_time - start_time;
        self.results[0].duration_sec = total_time.total_seconds()
        self.results[0].status = status

    def do_single_reboot(self):
        adb = self.adb

        #Issue the reset
#        adb.shell("su -c 'am start -a android.intent.action.ACTION_REQUEST_SHUTDOWN --ez KEY_CONFIRM true --activity-cl'")
        need_reset = True
        wait_seconds = 60 * 5
        reset_count = 0
        reset_max = 100
        while need_reset:

            if reset_count > reset_max:
                logging.error("Failed to do Reset after {0} tries, make sure this feature is working. Two ways: 1. Reset using the UI. 2. run adb shell am start -a android.intent.action.REBOOT --ez KEY_CONFIRM true".format(reset_max))
                raise RuntimeError

            logging.info('Reset try {0}/{1}'.format(reset_count, reset_max))
            self.adb.root()

            # A reboot tears down the activity service / adbd, so a non-zero return
            # or "Broken pipe" from the trigger command is expected, not a failure.
            adb.exception_on_command(False)
            res, out = adb.shell('am start -a android.intent.action.REBOOT --ez KEY_CONFIRM true')
            adb.exception_on_command(True)

            #wait for the device to go away.
            start_time = datetime.datetime.now()
            end_time = start_time
            total_time = end_time - start_time;

            adb.exception_on_command(False)
            while True:
                result, out = adb.getprop("ro.boot.bootdevice")
                if ": device " in out and "not found" in out:
                    logging.info('Device not found expected for reboot')
                    need_reset = False
                    break

                end_time = datetime.datetime.now()
                total_time = end_time - start_time;
                if int(total_time.total_seconds()) > wait_seconds:
                    logging.warning('Reset command did not take effect, trying again')
                    break
                time.sleep(5)

            adb.exception_on_command(True)

            reset_count = reset_count + 1

        adb.wait_for_ui()

        adb.mount_quirks()

        adb.exception_on_command(False)
        out = adb.flash_error()
        adb.exception_on_command(True)
        if '1' in out:
            logging.error("Flash error detected during reboot")
            raise RuntimeError


if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.DEBUG)
    logging.debug('Started reset test')
    fv = fv_framework.FVFrame(Adb())
    test = RebootActivityManager(fv)
    test.run()
    logging.info (str(test))
