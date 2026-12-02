import basetest
import logging
import csv
from adbdevice.adbdevice import Adb
import fv_framework
import threading
import time
import datetime
import re


class RebootTestBtn(basetest.BaseTest):

    def __init__(self, fv):
        ''' Every result must have the following values in a dictionary '''
        self.adb = fv.adb
        self.fv = fv
        self.iterations = 100
        res = basetest.BaseResult()
        res.test_ran = 0
        res.status = 'FAIL'
        res.version = '1.0'
        res.description = 'Reboot the device through UI option using buttons'
        res.id_str = 'p2'
        res.result_id = '2.1'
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

        powerbtn = self.get_power_button()
        adb = self.adb

        status = 'PASS'
        for i in range(1, self.iterations + 1):
            try:
                logging.info('Reboot iteration {0}/{1} ({2}%)'.format(i, self.iterations, i * 100 / self.iterations))
                self.do_single_reboot(powerbtn)
            except:
                status = 'FAIL'
                break

            self.results[0].value = i

        end_time = datetime.datetime.now()
        total_time = end_time - start_time;
        self.results[0].duration_sec = total_time.total_seconds()
        self.results[0].status = status

    def do_single_reboot(self, powerbtn):
        adb = self.adb

        went_down = 0
        while went_down == 0:
            adb.press_key('MENU')
            logging.debug ('Show the dialog for Power button')
            adb.shell('sendevent {0} 1 116 1 ; sendevent {0} 0 0 0'.format(powerbtn))
            #Wait, simulating long press
            time.sleep(5)
            adb.shell('sendevent {0} 1 116 0 ; sendevent {0} 0 0 0'.format(powerbtn))

            adb.press_key('DPAD_DOWN')
            adb.press_key('DPAD_CENTER')

            #wait for 2 minutes for the device to go away.
            retry_count = 0
            adb.exception_on_command(False)
            while retry_count < 2 * 60 / 5:
                result, out = adb.getprop("ro.boot.bootdevice")
                if "error: device " in out and "not found" in out:
                    logging.info('Device not found expected for reboot')
                    went_down = 1
                    break
                time.sleep(5)
                retry_count = retry_count + 1;

            adb.exception_on_command(True)

            if went_down == 0:
                logging.info("Power button didn't work, retry.")

        adb.wait_for_ui()

        adb.exception_on_command(False)
        out = adb.flash_error()
        adb.exception_on_command(True)
        if '1' in out:
            logging.error("Flash error detected during reboot")
            raise RuntimeError



    def get_power_button(self):
        adb = self.adb
        res, out = adb.shell('getevent -S')
        if res != 0:
            logging.error("Error while running getevent")
            raise RuntimeError
        index = out.find('qpnp_pon')
        if index <= 0:
            index = out.find('power')
        if index <= 0:
            logging.error("Coudn't find the power button device")
            raise RuntimeError

        dev = re.findall(r'(\/dev\/input\/event\d+)', out[:index])[-1]
        logging.debug('Power button device is {0}'.format(dev))
        return dev



if __name__ == "__main__":
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=logging.DEBUG)
    logging.debug('Started reset test')
    fv = fv_framework.FVFrame(Adb())
    test = RebootTestBtn(fv)
    test.run()
    logging.info (str(test))
