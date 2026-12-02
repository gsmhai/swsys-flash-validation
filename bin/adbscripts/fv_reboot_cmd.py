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


class RebootCommand(basetest.BaseTest):

    def __init__(self, fv, iterations = 100):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.iterations = iterations
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Reboot the device through shell reboot command'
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

    def run(self):
        #Get the power button device.
        self.results[0].test_ran = 1

        start_time = datetime.datetime.now()

        adb = self.adb
        adb.shell('root')

        status = 'PASS'
        for i in range(1, self.iterations + 1):
            try:
                logging.info('Reboot iteration {0}/{1} ({2}%)'.format(i, self.iterations, i * 100 / self.iterations))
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
        time.sleep(2)
        adb.shell('reboot')

        #wait for the device to go away.
        go_down_count = 0
        adb.exception_on_command(False)
        while True:
            result, out = adb.getprop("ro.boot.bootdevice")
            if ": device " in out and "not found" in out:
                logging.info('Device not found expected for reboot')
                break
            time.sleep(5)
            go_down_count = go_down_count + 1

        adb.exception_on_command(True)
        adb.wait_for_ui()

        # Execute mount quirks
        adb.mount_quirks()

        time.sleep(1)
        adb.exception_on_command(False)
        out = adb.flash_error()
        adb.exception_on_command(True)
        if '1' in out:
            logging.error("Flash error detected during reboot")
            raise RuntimeError

class RebootCommand_LC(basetest.BaseTest):

    def __init__(self, fv, iterations = 100):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.iterations = iterations
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Reboot the device through shell reboot command'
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

    def run(self):
        #Get the power button device.
        self.results[0].test_ran = 1

        start_time = datetime.datetime.now()

        adb = self.adb

        status = 'PASS'
        for i in range(1, self.iterations + 1):
            try:
                logging.info('Reboot iteration {0}/{1} ({2}%)'.format(i, self.iterations, i * 100 / self.iterations))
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

        adb.exception_on_command(False)
        response, out = adb.run_command_line_LC('cat /proc/sys/kernel/random/boot_id')
        if (response != 0):
            logging.error("Couldn't read boot ID")
            raise RuntimeError

        old_boot_id = out.strip()

        adb.shell('sudo reboot')
        go_down_count = 0
        while True:
            response = os.system("ping {0} -c 1".format(adb.ip_address))
            if response != 0:
                logging.info('Device not found expected for reboot')
                break
            time.sleep(5)
            go_down_count = go_down_count + 1

        time.sleep(1)
        iteration = 1
        while iteration < 1001:
            response = os.system("ping {0} -c 1".format(adb.ip_address))
            if response == 0:
                response, out = adb.run_command_line_LC('cat /proc/sys/kernel/random/boot_id')
                if response == 0:
                    new_boot_id = out.strip()
                    if (old_boot_id != new_boot_id):
                        logging.info('Reboot successful, device is up!')
                        break
            else:
                if (iteration == 1000):
                    logging.error("The device didn't up for {0} times checking".format(iteration))
                logging.info('device is down!')
            iteration = iteration + 1

        out = adb.flash_error()
        adb.exception_on_command(True)
        if '1' in out:
            logging.error("Flash error detected during reboot")
            raise RuntimeError

if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.INFO)
    logging.debug('Started reset test')
    fv = fv_framework.FVFrame(Adb())
    test = RebootCommand(fv)
    test.run()
    logging.info (str(test))
