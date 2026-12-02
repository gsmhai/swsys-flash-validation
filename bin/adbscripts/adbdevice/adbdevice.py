'''
Class for controlling a Android device connected through ADB.
'''

import subprocess
import logging
import re
import datetime
import time
import threading
import string
import os
import sys


def run_command_line(command_line = 'NO_COMMAND_GIVEN'):

    logging.debug("RUN: '{0}'".format(command_line))
    try:
        P = subprocess.Popen(command_line, stdout = subprocess.PIPE, stderr = subprocess.STDOUT,
                             shell = True, universal_newlines=True, encoding='utf-8', errors='ignore')
        out, err = P.communicate()
        out = re.sub(r'\r+\n', r'\n', out)
        logging.debug("Command '{0}' output: '{1}'".format(command_line, out))
        result = P.wait()

        if result != 0:
            if err != None:
                logging.warning("Command '{0}' failed to run, error:{1}".format(command_line, err))
            else:
                logging.warning("Command '{0}' failed to run, output:{1}".format(command_line, out))

        return result, out

    except Exception as e:
        logging.error("Exception while running command '%s': %s", command_line, str(e))
        return -1, None

BUILD_TYPE_LA = 'LA'
BUILD_TYPE_LE = 'LE'
BUILD_TYPE_LC = 'LC'

class Adb(object):
    '''Class used to control an ADB device. ADB commands that are delievered
    by this class use the device's serial, so multiple devices using this class
    should work just fine. This class also installs and launches apps based off
    of the repo given'''

    def __init__(self, serial = None, ip_address = None, Flashval_LC = 0, QLI_target = 0, test_path = '/data'):
        ''' Initalize the ADB device handle.

        param serial   use this adb device serial number

        '''

        self.width = 0
        self.height = 0
        self.serial = ''
        self.raise_exception = True
        self.bootdevice = None
        self.ufs_err_state_path = None
        self.ufs_err_count_path = None
        self.ufs_err_hist_path = None
        self.emmc_err_state_path = None
        self.nvme_ctrl = None
        self.ip_address = ip_address
        self.QLI_target = QLI_target
        self.test_path = test_path
        if Flashval_LC == 0:
            self.build_type = None
        else:
            self.build_type = BUILD_TYPE_LC

        self.MAX_PA_ERR_CNT = 3
        self.MAX_DL_ERR_CNT = 3
        self.phy_ber_exceeded = None
        self.mount = "NONE"

        # Set the serial
        if serial is None:
            self.serial = ''
            if self.build_type != BUILD_TYPE_LC:
                result, out = run_command_line("adb devices")
                for line in out.splitlines():
                    match = re.search("^([0-9a-fA-F]+)\s+device", line)
                    if match is not None:
                        if len(out.splitlines()) > 3:
                            logging.error("More than one device is connected.")
                            raise Exception("More than one device is connected.")
                        self.serial = match.group(1)
                        break
            else:
                result, out = self.run_command_line_LC('busybox devmem 0x00786134')
                res = out.strip()
                self.serial = res

            if self.serial == '':
                logging.error("There doesn't appear to be a device plugged in")
                raise Exception("There doesn't appear to be a device plugged in")
        else:
            self.serial = serial

    ##### COMMAND METHODS #####

    def _adb(self, command = ''):
        """Run the adb command specified by ctype and command and return stdout"""
        retry_count = 0
        count = 0
        while True:
            result, out = run_command_line("adb -s {0} {1}".format(self.serial, command))

            if "error: protocol fault" in out or \
               "error: cannot connect to daemon:" in out:
                logging.info("ADB error, retrying")
            elif "error: device offline" in out:
                logging.info("ADB device offline, togle USB and, retrying in 5 seconds")
                time.sleep(5)
            elif "error: closed" in out:
                logging.info("ADB closed the connection, wait 5 seconds and try again.")
                time.sleep(5)
            elif "adb: unable to connect for root: closed" in out:
                logging.info("ADB daemon (adbd) on the target does not support root command")
                result = 0
                break
            elif "timeout expired while waiting for device" in out or \
                "adb: unable to connect for root:" in out and count < 5:
                logging.info("ADB timeout expired  while waitng for device")
                time.sleep(5)
            elif self.raise_exception and 'error: device ' in out and ' not found' in out and retry_count < 24 :
                logging.info("ADB device not found, retry longer before returning failure")
                time.sleep(5)
            elif result != 0 and self.raise_exception:
                raise RuntimeError
            else:
                break

            retry_count = retry_count + 1
            count = count + 1

        return result, out

    def exception_on_command (self, state):
        """ Sets if the commands should return an error or raise an exception. """
        self.raise_exception = state
        return

    def set_serial(self, serial):
        self.serial = serial
        return

    def device_present(self):
        ''' Checks if the device is connected through USB '''
        if self.build_type != BUILD_TYPE_LC:
            result, out = run_command_line("adb devices")
        else:
            response = os.system("ping -c 1 " + self.adb.ip_address)
            if (response == 0):
                logging.debug('{0} is up!'.format(self.adb.ip_address))
                return True

        if self.serial in out:
            return True

        return False

    ##### DERIVED COMMAND METHODS #####

    def shell(self, command):
        """Run the adb shell command and return stdout"""
        if self.build_type != BUILD_TYPE_LC:
            result, out = self._adb('shell "{0}"'.format(command))
        else:
            result, out = self.run_command_line_LC('{0}'.format(command))

        ### Remove empty lines from output ###
        out = os.linesep.join(
            [
                line for line in out.splitlines()
                if line
            ]
        )

        return result, out

    def shell_script(self, command):
        """Run the adb shell command and return stdout"""
        result, out = self._adb('shell "/system/bin/sh {0}"'.format(command))
        return result, out

    def install(self, path_to_apk):
        result, out = self._adb("install {0}".format(path_to_apk))
        return result

    def set_width_height(self):
        """Set self.width and self.height to the correct values given the device's
        current orientation"""
        result, out = self.shell('dumpsys display')
        match = re.search('deviceWidth=([1-9][0-9]+)', out)
        if match is not None:
            self.width = int(match.group(1))
        else:
            raise Exception("Could not find device width")
        match = re.search('deviceHeight=([1-9][0-9]+)', out)
        if match is not None:
            self.height = int(match.group(1))
        else:
            raise Exception("Could not find device height")
        return out

    def root(self):
        """Roots the device. Blocks until finished."""
        if self.build_type != BUILD_TYPE_LC:
            old = self.raise_exception
            result, o1 = self._adb('wait-for-device')
            result, o2 = self._adb('root')
            result, o3 = self._adb('wait-for-device')
            self.raise_exception = False
            result, o4 = self._adb('shell setprop debug.rootbackdoor 1')
            self.raise_exception = old
            return o1 + o2 + o3 + o4
        else:
            result = -1
            iteration = 1
            while(iteration < 11):
                iteration = iteration + 1
                response = os.system("ping -c 1 " + self.ip_address)
                if (response == 0):
                    logging.debug('{0} is up!'.format(self.ip_address))
                    result = response
                    break
                else:
                    if (iteration == 11):
                        logging.error("The device didn't up for {0} times checking".format(iteration))
                    logging.debug('{0} is down!'.format(self.ip_address))

            return result

    def reboot(self):
        """Reboots the device. Blocks until finished."""
        logging.info('Rebooting the Device')
        result, o1 = self._adb('reboot')
        result, o2 = self._adb('wait-for-device')
        return o1 + o2

    def run_command_line_LC(self, command_line = 'NO_COMMAND_GIVEN'):

        logging.debug("RUN: '{0}'".format(command_line))
        count = 0
        retry_count = 0
        while True:
            P = subprocess.Popen("plink -no-antispoof -ssh {user}@{host} -pw test0000 {cmd}".format(user='root', host=self.ip_address, cmd=command_line),stdout=subprocess.PIPE, stderr=subprocess.PIPE, shell=True)
            out = P.communicate()[0]
            out = out.decode()
            out = re.sub(r'\r+\n', r'\n', out)
            logging.debug("Command '{0}' output: '{1}'".format(command_line, out))
            result = P.wait()
            if result != 0:
                logging.warning("Command '{0}' failed to run, output:{1}".format(command_line, out))

            if 'Connection refused' in out or \
               'Authentication(publickey) failed.' in out or \
               'Permission denied (publickey,keyboard-interactive)' in out:
                logging.info("Connection refused or Authentication failed  Check you have correct access.")
            elif 'Connection timed out' in out and count < 5 :
                logging.info("SSH Timeout expired while connecting")
                time.sleep(5)
            elif self.raise_exception and 'No route to host' in out and retry_count < 24 :
                logging.info("NO host found or ip not up yet, pass correct ip address or retry again")
                time.sleep(5)
            elif result != 0 and self.raise_exception:
                raise RuntimeError
            else:
                break

            retry_count = retry_count + 1
            count = count + 1

        return result, out

    def wait_for_device(self, timeout = None):
        info_timeout = 5 * 60
        start_time = datetime.datetime.now()
        end_time = start_time
        info_time = start_time
        total_time = end_time - start_time;
        found = 0
        while timeout == None or total_time.total_seconds() < timeout:

            # Check if the device is up in adb devices.
            result, out = self._adb("devices")
            for line in out.splitlines():
                regexp = "{0}\s+device".format(self.serial)
                match = re.search(regexp, line)
                if match != None:
                    found = 1
                    break

            # Print out a warning if it the device doesnt come up after a
            # period of time.
            end_time = datetime.datetime.now()
            info_total_time = end_time - info_time;
            total_time = end_time - start_time;
            if info_total_time.total_seconds() > info_timeout and found == 0:
                logging.warning("The device hasn't shown up on adb devices after {0}, please check if the device is up. Unplug and replug USB to verify USB and ADB is OK. Do not power cycle the device.".format(str(total_time)))
                info_time = datetime.datetime.now()

            # Not yet up, wait for some time before checking again.
            if found == 0:
                time.sleep(30)
            else:
                break

            end_time = datetime.datetime.now()
            total_time = end_time - start_time;

        if found == 0:
            logging.error ("The device didn't show up on adb devices after {0}".format(str(total_time)))

        return result, out

    def reboot_to_ui(self, max_seconds = 10 * 60):
        """Reboots the device. Blocks until UI is up finished.
        param max_seconds Maximum number of seconds to wait for the UI to come up.
        return True if successfull, false on timeout. """
        logging.info('Rebooting the Device')
        result, o1 = self._adb('reboot')
        return self.wait_for_ui(max_seconds)

    def wait_for_ui(self, max_seconds = 10 * 60):

        logging.info('Wait for device to show up in adb')
        self.raise_exception = False
        result, build_type = self.get_buildtype();
        if build_type == BUILD_TYPE_LC:
            return True

        result, o2 = self.wait_for_device()
        if result != 0:
            logging.error('Device failed to appear in adb after reboot')
            return False

        self.root()
        if build_type == BUILD_TYPE_LE:
            return True

        logging.info('Waiting for UI')
        start_time = datetime.datetime.now()
        end_time = start_time
        total_time = end_time - start_time;
        result = False
        time_getprop_check = 4 * int(max_seconds)/5
        time_dumpsys_check = int(max_seconds) - time_getprop_check

        def check_boot_complete():
            res, dev_bootcomplete = self.getprop('dev.bootcomplete')
            if res != 0 or not '1' in dev_bootcomplete:
                return False

            res, bootanim_svc = self.getprop('init.svc.bootanim')
            if res == 0 and 'stopped' in bootanim_svc:
                return True

            res, bootanim_exit = self.getprop('service.bootanim.exit')
            if res == 0 and '1' in bootanim_exit:
                return True

            return False

        # First phase: Check only system properties
        while int(total_time.total_seconds()) < time_getprop_check:
            if check_boot_complete():
                logging.info('Boot confirmed via system properties - system services are ready')
                result = True
                time.sleep(2)
                break

            end_time = datetime.datetime.now()
            total_time = end_time - start_time;
            time.sleep(5)

        # Second phase: Check properties and UI indicators
        if result == False:
            logging.warning('Boot not confirmed by system properties. Continuing to check properties with UI indicators as fallback.')
            while int(total_time.total_seconds()) < max_seconds:
                if check_boot_complete():
                    logging.info('Boot confirmed via system properties - system services are ready')
                    result = True
                    time.sleep(2)
                    break

                res, window = self.shell('dumpsys window windows | grep mCurrentFocus')
                if res == 0 and ('com.android.launcher' in window or 'StatusBar' in window):
                    logging.info('Boot confirmed via UI indicators - adding safety delay before proceeding')
                    result = True
                    time.sleep(5)
                    break

                end_time = datetime.datetime.now()
                total_time = end_time - start_time;
                time.sleep(5)

        if result == False:
            logging.error('Waited for {0} seconds for the device to boot, but getprop and dumpsys do not report it has booted. returning false'.format(max_seconds))
        else:
            logging.info('UI is up! we can continue.')

        self.raise_exception = True
        return result

    def get_serial_number(self):
        """
        To find the serial number of the device
        """
        result, out = self.run_command_line_LC('busybox devmem 0x00786134')
        return result, out

    def get_prop_proc(self, prop):
        """
        To find out properties using virtual file system
        """
        logging.info('Checking for {0}'.format(prop))
        res = ''
        if self.build_type != BUILD_TYPE_LC:
            result, out = self.shell("cat /proc/cmdline")
        else:
            result, out = self.run_command_line_LC('cat /etc/lsb-release')


        if(prop in out):
            if self.build_type != BUILD_TYPE_LC:
                res = (out.split((prop + "="))[1]).split(" ")[0]
            else:
                res = (str(out).split((prop + "="))[1]).split("\n")[0]


            logging.info('Found the {0} to be {1}'.format(prop, res))

        return result, res

    def get_buildtype(self):
        """
        To check whether the build is LA or LE
        """
        if self.build_type != None:
            return 0, self.build_type

        logging.info('Checking for build type.')

        # For LC we could determine the build type by using the commented code
        # below. There is no need for it because we must know if the build type
        # is LC in order to send commands query the device to get the build type.
        # result, out = self.run_command_line_LC('cat /etc/lsb-release')
        # if('CHROMEOS_RELEASE_NAME=Chrome OS\n' in out):
        #    logging.info('Found the device to be LC')
        #    return result, "LC"

        result, out = self.getprop("ro.build.version.release")
        if ('LE' in out):
            logging.info('Found the device to be LE')
            self.build_type = BUILD_TYPE_LE
        else:
            result, out = self.getprop("ro.build.version.sdk")
            try:
                float(out)
                logging.info('Found the device to be LA')
                self.build_type = BUILD_TYPE_LA
            except ValueError:
                logging.info('Found the device to be LE')
                self.build_type = BUILD_TYPE_LE

        return result, self.build_type

    def drop_caches(self):
        result, out = self.shell('echo 3 > /proc/sys/vm/drop_caches')
        return result

    def screenshot(self, outfile):
        result, o1 = self.shell("screencap -p /storage/sdcard1/screen.png")
        result, o2 = self._adb("pull /storage/sdcard1/screen.png" + ' ' + outfile)
        result, o3 = self.shell("rm /storage/sdcard1/screen.png")
        return o1 + o2 + o3

    def press_key(self, key_code, long_press = False):
        key_code = str(key_code)
        if not key_code.isdigit():
            if not key_code.startswith("KEYCODE_"):
                key_code = "KEYCODE_" + key_code
        if long_press:
            result, out = self.shell('input keyevent --longpress {0}'.format(key_code.upper()))
            return result
        else:
            result, out = self.shell('input keyevent {0}'.format(key_code.upper()))
            return result

    def turn_screen_off(self):
        return self.press_key("ENDCALL")

    def turn_screen_on(self):
        out = []
        while True:
            result, response = self.shell('dumpsys power')
            out.append(response)

            if "mPowerRequest=screenState=0" in response: # Screen is off
                out.append(self.press_key('POWER'))
                out.append(self.press_key('MENU'))
                break
            else: # Screen is already on, toggle it to ensure we are past lock screen
                out.append(self.turn_screen_off())
                time.sleep(1)

        return ''.join(out)

    def logcat_poll(self, match = ' ', max_seconds = 5 * 60):
        ''' Poll the log logcat for the given string. Timeout if more than max_seconds have passed.

        param match       String to search for (case insensitive)
        param max_seconds Maximum number of seconds to wait)
        '''

        start_time = datetime.datetime.now()
        end_time = start_time
        total_time = end_time - start_time;
        while int(total_time.total_seconds()) < int(max_seconds):
            result, out = self.shell('logcat -d -v time')
            # Check if the output has the string.
            result = re.search(match, out, re.IGNORECASE)
            if result:
                return True
            end_time = datetime.datetime.now()
            total_time = end_time - start_time;
            time.sleep(5)

        return False

    def push(self, host_path, target_path):
        if self.build_type != BUILD_TYPE_LC:
            result, out = self._adb("push {0} {1}".format(host_path, target_path))
        else:
            result = os.system("pscp -pw test0000 {0} root@{1}:{2}".format(host_path, self.ip_address, target_path))
        return result

    def pull(self, target_path, host_path):
        if self.build_type != BUILD_TYPE_LC:
            result, out = self._adb("pull {0} {1}".format(target_path, host_path))
        else:
            result = os.system("pscp -pw test0000 root@{0}:{1} {2}".format(self.ip_address, target_path, host_path))
        return result

    def rm(self, path):
        result, out = self.shell('rm -rf {0}'.format(path))
        return result

    def dmesg(self, dmesg_file):
        ''' Write the output of dmesg to a file'''

        result, out = self.shell('dmesg')
        if result == 0:
            logfile = open(dmesg_file, 'w+')
            logfile.write(out)
            logfile.close()

        return result, out

    def logcat(self, logcat_file):
        ''' Write the output of dmesg to a file'''

        if self.build_type != BUILD_TYPE_LC:
            result, out = self.shell('logcat -d -v time')
        else:
            result, out = self.run_command_line_LC('dmesg')
            if result == 0:
                logfile = open(logcat_file, 'w+')
                logfile.write(str(out))
                logfile.close()

        return result, out


    def _dmesg_handler(self, logfile):
        ''' check every second '''

        last_line = ""
        logging.info("Starting dmesg handler thread")
        while True:
            result, out = self.shell('dmesg')
            #match last line of file with this
            index = out.find(last_line)
            if index == -1:
                index = 0
            index += len(last_line)
            logfile.write(out[index:])
            last_line = out.splitlines()[-1]
            time.sleep(5)
            if self._dmesg_stop_event.isSet():
                logging.info("Stopping dmesg handler thread")
                logfile.close()
                break

    def dmesg_log_start(self, log_path):
        ''' Saves all the logs in dmesg to a file using adb'''
        logfile = open(log_path, 'w+')
        dmesg = threading.Thread(target = self._dmesg_handler, args = (logfile, ))
        self._dmesg_stop_event = threading.Event()
        self._dmesg_stop_event.clear()

        dmesg.start()
        return

    def dmesg_log_stop(self):
        self._dmesg_stop_event.set()
        return

    def available_bytes(self, mountpoint):
        ''' Gets the available space in the given mountpoint using df '''
        self.shell("chmod 777 /data/busybox/busybox")
        result, out = self.shell('/data/busybox/busybox df -B 1')
        lines = out.split("\n")
        for line in lines:
            if mountpoint in line:
                data = line.split()
                #example output ['/dev/block/dm-0', '10190136', '586508', '9603628', '6%', '/data']
                #that coresponds to Filesystem       1K-blocks    Used Available Use% Mounted on
                return int(data[3])

        return None

    def getprop(self, prop):
        old = self.raise_exception
        self.raise_exception = False
        command = "getprop {0}".format(prop)
        res, out = self.shell(command)
        self.raise_exception = old
        return res , out.rstrip()

    def cat(self, path):
        ''' Return the result of the command and the output of cat. Useful
        when reading debugfs entries '''

        command = 'cat {0}; echo $?'.format(path)
        adb_res,adb_out = self.shell(command)
        adb_out = adb_out.rstrip()
        lines = adb_out.splitlines()
        if not lines:
            return -1, ""
        try:
            res = int(lines[-1])
            out = '\n'.join(lines[:-1])
        except ValueError:
            # Couldn't parse exit code
            return -1, adb_out

        # Remove non-printable characters
        printable = set(string.printable)
        out = ''.join(filter(lambda x: x in printable, out))
        return res, out

    def board_temperature(self):
        """Get board temperature from thermal zones based on chip type."""

        def _read_temperature_from_zone(zone_path):
            res, temp = self.cat('{0}temp'.format(zone_path))
            if res != 0:
                return res, None
            return res, str(float(temp) / 1000)

        def _find_thermal_zone(thermal_name):
            """Helper function to find thermal zone by name."""
            res, out = self.shell('grep -r "{0}" /sys/class/thermal/thermal_zone*/type'.format(thermal_name))
            if res == 0 and thermal_name in out:
                zone = out.split('type:')[0]
                return True, zone
            return False, None

        chip_name_paths = ['/sys/devices/soc0/chip_id', '/sys/devices/soc0/chip_name']
        chip_name = ''

        for chip_name_node in chip_name_paths:
            res, out = self.shell('ls {0}'.format(chip_name_node))
            if res == 0 and 'No such file or directory' not in out:
                res, chip_name = self.cat(chip_name_node)
                break

        if res != 0:
            logging.warning('Failed to get chip name, using default thermal zones')

        if 'SM8750' in chip_name:
            res, temp = self.cat('/sys/class/thermal/thermal_zone65/temp')
            if res != 0:
                return res, 'TEMPERATURE_UNKNOWN'
            return res, str(float(temp) / 1000)
        elif 'SM8850' in chip_name:
            thermal_zones = ['sys-therm-2']
        elif 'SM8975' in chip_name:
            res, out = self.shell('dumpsys thermalservice | grep skin')
            if res == 0:
                matches = re.findall(r'mValue=(-?\d+\.\d+)', out)
                if len(matches) >= 2:
                    temp = matches[1]
                    return res, temp
                else:
                    return res, 'TEMPERATURE_UNKNOWN'
            else:
                return res, 'TEMPERATURE_UNKNOWN'
        else:
            # Other chips - try thermal zones in order of preference
            thermal_zones = ['xo_therm', 'xo-therm-adc', 'xo-therm', 'sys-therm-6']

        for thermal_name in thermal_zones:
            found, zone = _find_thermal_zone(thermal_name)
            if found:
                res, temp = _read_temperature_from_zone(zone)
                if temp is None:
                    return res, 'TEMPERATURE_UNKNOWN'
                return res, temp

        logging.warning('Failed to retrieve temperature: node not found')
        return res, 'TEMPERATURE_UNKNOWN'

    def get_bootdevice_type (self):
        if self.bootdevice == None:
            if self.build_type != BUILD_TYPE_LC:
                res, bootdevice = self.getprop("ro.boot.bootdevice")
                out = bootdevice.rstrip()
                if len(bootdevice) <= 1 or 'not found' in bootdevice:
                     res, out = self.get_prop_proc("bootdevice")
            else:
                res, out = self.run_command_line_LC('rootdev')

            if 'ufs' in out:
                self.bootdevice = 'ufs'
            elif 'sdhci' in out or 'sdcc' in out or 'mmcblk1' in out:
                self.bootdevice = 'emmc'
            elif 'nvme' in out:
                self.bootdevice = 'nvme'
            elif self.QLI_target:
                res, out = self.shell('ls -l /dev/disk/by-partlabel/system')
                if res!=0 or 'No such file' in out:
                    res, out = self.shell('ls -l /dev/disk/by-partlabel/rootfs')

                if "sd" in out:
                    self.bootdevice = 'ufs'
                elif 'mmcblk' in out:
                    self.bootdevice = 'emmc'
                elif 'nvme' in out:
                    self.bootdevice = 'nvme'

            if self.bootdevice == None and self.build_type != BUILD_TYPE_LC:
                # The bootdevice property (and, for QLI targets, the
                # partition-label fallback) can still come up empty, so probe
                # the block-device sysfs nodes directly to identify the
                # storage type. These are the same nodes the flash_* readers
                # use.
                if self._get_nvme_controller() != None:
                    self.bootdevice = 'nvme'
                else:
                    self.exception_on_command(False)
                    res, out = self.shell('ls /sys/block/sda')
                    if res == 0 and 'No such file' not in out:
                        self.bootdevice = 'ufs'
                    else:
                        res, out = self.shell('ls /sys/block/mmcblk0')
                        if res == 0 and 'No such file' not in out:
                            self.bootdevice = 'emmc'
                    self.exception_on_command(True)

            if self.bootdevice == None:
                raise Exception("Unknown boot device")

        return self.bootdevice

    def get_baseband (self):
        res, baseband = self.getprop("ro.boot.baseband")
        baseband = baseband.rstrip()
        if len(baseband) <= 1:
            res, baseband = self.get_prop_proc("baseband")
        return res, baseband


    def _get_nvme_controller(self):
        ''' Discover and cache the NVMe controller index (e.g. "nvme0").

        The NVMe device does not always enumerate as controller 0, so probe a
        small range and remember the first one that exists. Returns the
        controller name (e.g. "nvme0") or None if none is found. '''
        if self.nvme_ctrl != None:
            return self.nvme_ctrl

        logging.info("Looking for a valid NVMe controller.")
        old = self.raise_exception
        self.raise_exception = False
        for index in range(2):
            ctrl = 'nvme{0}'.format(index)
            path = '/sys/class/nvme/{0}/state'.format(ctrl)
            if self.build_type != BUILD_TYPE_LC:
                res, out = self.shell('ls {0}'.format(path))
            else:
                res, out = self.run_command_line_LC('ls {0}'.format(path))
            if res == 0 and 'No such file' not in out:
                self.nvme_ctrl = ctrl
                logging.info('Found valid NVMe controller "{0}"'.format(self.nvme_ctrl))
                break
        self.raise_exception = old

        return self.nvme_ctrl

    def flash_vendor(self):
        ''' Flash vendor, it depends if it is UFS, eMMC or NVMe '''

        res = -1
        out = self.get_bootdevice_type();
        if 'ufs' in out:
            res, out = self.cat('/sys/bus/scsi/devices/0:0:0:0/vendor')
        elif 'emmc' in out:
            if self.build_type != BUILD_TYPE_LC:
                res, out = self.cat('/sys/block/mmcblk0/device/manfid')
            else: # Running LC
                res, out = self.run_command_line_LC('cat /sys/block/mmcblk1/device/manfid')
                res1 = out.strip()
                out = res1
        elif 'nvme' in out:
            # NVMe has no dedicated vendor node; the model string identifies
            # the vendor (e.g. "Samsung SSD 980 PRO 1TB").
            ctrl = self._get_nvme_controller()
            if ctrl != None:
                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat('/sys/class/nvme/{0}/model'.format(ctrl))
                else: # Running LC
                    res, out = self.run_command_line_LC('cat /sys/class/nvme/{0}/model'.format(ctrl))
                # The model field is fixed-width, space-padded ASCII.
                out = out.strip()

        if res != 0:
            out = 'UNKNOWN'

        return res, out

    def flash_model(self):
        ''' Flash model, it depends if it is UFS, eMMC or NVMe '''
        res = -1
        out = self.get_bootdevice_type();
        if 'ufs' in out:
            res, out = self.cat('/sys/bus/scsi/devices/0:0:0:0/model')
        elif 'emmc' in out:
            if self.build_type != BUILD_TYPE_LC:
                res, out = self.cat('/sys/block/mmcblk0/device/name')
            else: # Running LC
                res, out = self.run_command_line_LC('cat /sys/block/mmcblk1/device/name')
                line = out.strip()
                out = line
        elif 'nvme' in out:
            ctrl = self._get_nvme_controller()
            if ctrl != None:
                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat('/sys/class/nvme/{0}/model'.format(ctrl))
                else: # Running LC
                    res, out = self.run_command_line_LC('cat /sys/class/nvme/{0}/model'.format(ctrl))
                # The model field is fixed-width, space-padded ASCII.
                out = out.strip()

        if res != 0:
            out = 'UNKNOWN'

        return res, out

    def flash_rev(self):
        ''' Flash revision, it depends if it is UFS, eMMC or NVMe '''

        res = -1
        out = self.get_bootdevice_type();
        if 'ufs' in out:
            res, out = self.cat('/sys/bus/scsi/devices/0:0:0:0/rev')
        elif 'emmc' in out:
            if self.build_type != BUILD_TYPE_LC:
                res, out = self.cat('/sys/kernel/debug/mmc0/fw_version')
                if res != 0:
                    logging.debug('Entry /sys/kernel/debug/mmc0/fw_version not present, fall back')
                    res, out = self.cat('/sys/block/mmcblk0/device/fwrev')
            else:
                res, out = self.run_command_line_LC('cat /sys/kernel/debug/mmc1/fw_version')
                if res != 0:
                    logging.debug('Entry /sys/kernel/debug/mmc1/fw_version not present, fall back')
                    res, out = self.run_command_line_LC('cat /sys/block/mmcblk1/device/fwrev')
                    line = out.strip()
                    out = line
        elif 'nvme' in out:
            ctrl = self._get_nvme_controller()
            if ctrl != None:
                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat('/sys/class/nvme/{0}/firmware_rev'.format(ctrl))
                else: # Running LC
                    res, out = self.run_command_line_LC('cat /sys/class/nvme/{0}/firmware_rev'.format(ctrl))
                # The firmware_rev field is fixed-width, space-padded ASCII.
                out = out.strip()

        if res != 0:
            out = 'UNKNOWN'

        return res, out

    def _flash_check_error_count(self):
        ''' Get the number of pa/dl errors and fail if it is too high '''
        res = -1
        out = self.get_bootdevice_type()
        if 'ufs' in out:
            if self.ufs_err_count_path == None:
                logging.info("Looking for a valid path for UFS error count.")
                ufs_err_count_paths = ["/sys/bus/platform/devices/*.ufshc/qcom/err_count",
                                       "/d/1d84000.ufshc/show_hba",
                                       "/d/4804000.ufshc/show_hba",
                                       "/d/ufshcd0/show_hba",
                                       "/sys/kernel/debug/ufshcd/1d84000.ufs/stats", # QLI target path
                                       "/sys/kernel/debug/ufshcd/1d84000.ufshc/stats", # Changes for Upstream Kernel
                                       "/sys/kernel/debug/ufshcd/1d44000.ufshc/stats", # QLI target path
                                     ]

                for err_count_path in ufs_err_count_paths:
                    res, out = self.shell('ls {0}'.format(err_count_path))
                    if res == 0 and ('err_count' in out or 'show_hba' in out or 'stats' in out) and not 'No such file or directory' in out:
                        if '*' in err_count_path:
                            # For wildcard paths, use the actual resolved path
                            paths = out.strip().split('\n')
                            self.ufs_err_count_path = paths[0]
                        else:
                            # For explicit paths, use the original path
                            self.ufs_err_count_path = err_count_path
                        logging.info('Found valid UFS error count at "{0}"'.format(self.ufs_err_count_path))
                        break

                if self.ufs_err_count_path == None:
                    logging.info('Skipping checking error count, no valid path found')
                    return 0

            # Read the error count file
            if self.build_type != BUILD_TYPE_LC:
                logging.debug("Reading: '{0}'".format(self.ufs_err_count_path))
                res, out = self.cat(self.ufs_err_count_path)
            else:
                res, out = self.run_command_line_LC('cat {0}'.format(self.ufs_err_count_path))

            if res != 0:
                logging.error('Failed to read the ufs error count entry')
                return 1

            if 'stats' in self.ufs_err_count_path:
                lines = out.split('\n')
                error_counts = {}
                total_errors = 0

                for line in lines:
                    line = line.strip()
                    if line and ':' in line:
                        if 'PHY Adapter Layer errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['pa_err_cnt_total'] = count
                            total_errors += count
                        elif 'Data Link Layer errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['dl_err_cnt_total'] = count
                            total_errors += count
                        elif 'Network Layer errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['network_err_cnt'] = count
                            total_errors += count
                        elif 'Transport Layer errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['transport_err_cnt'] = count
                            total_errors += count
                        elif 'Generic DME errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['dme_err_cnt'] = count
                            total_errors += count
                        elif 'Auto-hibernate errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['hibernate_err_cnt'] = count
                            total_errors += count
                        elif 'IS Fatal errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['fatal_err_cnt'] = count
                            total_errors += count
                        elif 'DME Link Startup errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['dme_link_startup_err_cnt'] = count
                            total_errors += count
                        elif 'PM Resume errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['pm_resume_err_cnt'] = count
                            total_errors += count
                        elif 'PM Suspend errors' in line:
                            try:
                                count = int(line.split(':')[-1].strip())
                            except ValueError:
                                count = 0
                            error_counts['pm_suspend_err_cnt'] = count
                            total_errors += count

                try:
                    pa_err = error_counts.get('pa_err_cnt_total', 0)
                    dl_err = error_counts.get('dl_err_cnt_total', 0)
                    dme_err = error_counts.get('dme_err_cnt', 0)
                    network_err = error_counts.get('network_err_cnt', 0)
                    transport_err = error_counts.get('transport_err_cnt', 0)
                    hibernate_err = error_counts.get('hibernate_err_cnt', 0)
                    fatal_err = error_counts.get('fatal_err_cnt', 0)
                    dme_link_startup_err = error_counts.get('dme_link_startup_err_cnt', 0)
                    pm_resume_err = error_counts.get('pm_resume_err_cnt', 0)
                    pm_suspend_err = error_counts.get('pm_suspend_err_cnt', 0)

                    logging.info('PHY Adapter Layer errors: {0}'.format(pa_err))
                    logging.info('Data Link Layer errors: {0}'.format(dl_err))
                    logging.info('Network Layer errors: {0}'.format(network_err))
                    logging.info('Transport Layer errors: {0}'.format(transport_err))
                    logging.info('Generic DME errors: {0}'.format(dme_err))
                    logging.info('Auto-hibernate errors: {0}'.format(hibernate_err))
                    logging.info('IS Fatal errors: {0}'.format(fatal_err))
                    logging.info('DME Link Startup errors: {0}'.format(dme_link_startup_err))
                    logging.info('PM Resume errors: {0}'.format(pm_resume_err))
                    logging.info('PM Suspend errors: {0}'.format(pm_suspend_err))

                    if total_errors > 0:
                        logging.error('UFS error is detected - Total: {0}'.format(total_errors))
                        return 1
                    else:
                        logging.info('No UFS errors detected')
                        return 0

                except Exception as e:
                    logging.warning('Error parsing error stats: {0}'.format(str(e)))
                    return 0
            else:
                show_hba = {}
                lines = out.split('\n')
                for line in lines:
                    if line != '':
                        if '=' in line:
                            key, equal, value = line.partition(' = ')
                        else:
                            key, equal, value = line.partition(': ')
                        show_hba[key] = int(value, 0)

                try:
                    logging.info('pa_err_cnt_total = {0}, dl_err_cnt_total = {1}, dme_err_cnt = {2}'.format(show_hba['pa_err_cnt_total'], show_hba['dl_err_cnt_total'], show_hba['dme_err_cnt']))
                    if self.phy_ber_exceeded == 0 and show_hba['dl_err_cnt_total'] > self.MAX_DL_ERR_CNT:
                        logging.error('dl_err_cnt_total too high')
                        return 1

                    if show_hba['pa_err_cnt_total'] > self.MAX_PA_ERR_CNT or show_hba['dl_err_cnt_total'] > self.MAX_DL_ERR_CNT:
                        logging.error('pa_err_cnt_total or dl_err_cnt_total too high')
                        return 1

                except:
                    logging.info('ufschd/show_hba does not contain the expected entries: pa_err_cnt_total, dl_err_cnt_total, dme_err_cnt')
                    return 0

        return 0

    def _flash_read_err_hist(self):
        if self.ufs_err_hist_path is None:
            ufs_err_hist_paths = [
                '/sys/devices/platform/soc/1d84000.ufshc/qcom/err_hist',
                '/sys/devices/platform/soc/4804000.ufshc/qcom/err_hist',
                '/sys/bus/platform/devices/1d84000.ufshc/qcom/err_hist',
                '/sys/bus/platform/devices/4804000.ufshc/qcom/err_hist',
            ]
            for err_hist_path in ufs_err_hist_paths:
                res, out = self.shell('ls {0}'.format(err_hist_path))
                if res == 0 and 'No such file' not in out and 'err_hist' in out:
                    self.ufs_err_hist_path = err_hist_path
                    logging.info('Found UFS err_hist at "{0}"'.format(self.ufs_err_hist_path))
                    break

        if self.ufs_err_hist_path is not None:
            res, out = self.cat(self.ufs_err_hist_path)
            if res == 0:
                logging.info('err_hist:\n{0}'.format(out))
            else:
                logging.warning('Failed to read err_hist from {0}'.format(self.ufs_err_hist_path))

    def _flash_check_ber_exceeded(self):
        ber_exceeded_paths = ["/sys/bus/platform/devices/1d84000.ufshc/qcom/",
                              "/sys/bus/platform/devices/4804000.ufshc/qcom/",
                             ]

        for ber_exceeded_dir in ber_exceeded_paths:
            res, out = self.shell('ls {0}'.format(ber_exceeded_dir))
            if res == 0 and 'ber_th_exceeded' in out:
                logging.info('Found valid ber_th_exceeded at "{0}'.format(ber_exceeded_dir))
                break

        if 'ber_th_exceeded' not in out:
            return -1

        ber_exceeded_path = '{0}ber_th_exceeded'.format(ber_exceeded_dir)
        if self.build_type != BUILD_TYPE_LC:
            res, out = self.cat(ber_exceeded_path)
        else:
            res, out = self.run_command_line_LC('cat {0}'.format(ber_exceeded_path))

        if res == 0 and '0' in out:
            return 0
        elif res == 0 and '1' in out:
            return 1

        return res

    def flash_error(self):
        ''' Gets if any error happened in flash. '''
        res = -1
        out = self.get_bootdevice_type()

        if 'ufs' in out:
            if self.ufs_err_state_path == None:
                logging.info("Looking for a valid path for UFS error state.")
                # Find the right path for the error state.
                ufs_paths = ["/sys/kernel/debug/1d84000.ufshc/",
                             "/sys/devices/platform/soc/1d84000.ufshc/qcom/",
                             "/sys/bus/platform/devices/4804000.ufshc/qcom/",
                             "/sys/kernel/debug/4804000.ufshc/",
                             "/sys/kernel/debug/ufshcd0/",
                             "/sys/kernel/debug/ufshcd/1d84000.ufs/", # Changes for QLI
                             "/sys/kernel/debug/ufshcd/1d84000.ufshc/", # Changes for Upstream Kernel
                             "/sys/kernel/debug/ufshcd/1d44000.ufshc/", # Changes for QLI
                         ]
                for err_state_dir in ufs_paths:
                    res, out = self.shell('ls {0}'.format(err_state_dir))
                    if res == 0 and 'err_state' in out:
                        self.ufs_err_state_path = '{0}err_state'.format(err_state_dir)
                        logging.info('Found valid UFS error state at "{0}'.format(self.ufs_err_state_path))
                        break

                    if res == 0 and 'saved_err' in out:
                        self.ufs_err_state_path = '{0}saved_err'.format(err_state_dir)
                        logging.info('Found valid UFS error state at "{0}'.format(self.ufs_err_state_path))
                        break

            if self.build_type != BUILD_TYPE_LC:
                res, out = self.cat(self.ufs_err_state_path)
            else:
                res, out = self.run_command_line_LC('cat {0}'.format(self.ufs_err_state_path))
            if res != 0:
                out = "1"
                logging.error('Failed to get the UFS flash error state.')

            res = self._flash_check_ber_exceeded()

            if res == 0:
                logging.info('The PHY BER threshold was not exceeded, will check DL error count')
                self.phy_ber_exceeded = 0;
                res = self._flash_check_error_count()
                if res != 0:
                    out = "1"
            elif res == 1:
                logging.info('The PHY BER threshold was exceeded')
                out = "1"
            elif res == -1:
                logging.info('Did not found valid ber_th_exceeded file, will check PHY and DL error count')
                res = self._flash_check_error_count()
                if res != 0:
                    out = "1"

            fec_err_cnt = self.get_pa_tfs_fec_error_count()
            if fec_err_cnt is not None:
                logging.info("Local PA_TFS_FECErrorCount = {0}, Peer PA_TFS_FECErrorCount = {1}".format(
                    fec_err_cnt['local'], fec_err_cnt['peer']))
                if (fec_err_cnt['local'] is not None and fec_err_cnt['local'] > 0) or \
                   (fec_err_cnt['peer'] is not None and fec_err_cnt['peer'] > 0):
                    logging.error("PA_TFS_FECErrorCount (local={0}, peer={1}) > 0".format(
                        fec_err_cnt['local'], fec_err_cnt['peer']))
                    out = "1"

            self._flash_read_err_hist()

        elif 'emmc' in out:

            if self.emmc_err_state_path == None:
                # Find the right path for the error state.
                logging.info("Looking for a valid path for eMMC error state.")
                emmc_paths = ["/sys/devices/platform/soc/4784000.sdhci/qcom/",
                              "/sys/devices/platform/soc/8804000.sdhci/qcom/",
                              "/sys/kernel/debug/mmc0/",
                              "/sys/kernel/debug/mmc1/",
                              "/sys/devices/platform/soc@0/7c4000.sdhci/qcom/",
                              "/sys/devices/platform/soc/4744000.sdhci/qcom/",
                              "/sys/devices/platform/soc/7c4000.sdhci/qcom/"
                         ]

                self.raise_exception = False
                for err_state_dir in emmc_paths:
                    res, out = self.shell('ls {0}'.format(err_state_dir))
                    if res == 0 and 'err_state' in out:
                        self.emmc_err_state_path = '{0}err_state'.format(err_state_dir)
                        logging.info('Found valid eMMC  error state at "{0}'.format(self.emmc_err_state_path))
                        break

                self.raise_exception = True

                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat(self.emmc_err_state_path)
                else:
                    res, out = self.run_command_line_LC('cat {0}'.format(self.emmc_err_state_path))

                if res != 0:
                    out = "1"
                    logging.error('Failed to get the eMMC flash error state.')

        elif 'nvme' in out:

            ctrl = self._get_nvme_controller()
            if ctrl == None:
                out = "1"
                logging.error('Failed to find a valid NVMe controller.')
            else:
                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat('/sys/class/nvme/{0}/state'.format(ctrl))
                else: # Running LC
                    res, out = self.run_command_line_LC('cat /sys/class/nvme/{0}/state'.format(ctrl))
                    out = out.strip()
                if res != 0:
                    out = "1"
                    logging.error('Failed to get the NVMe flash error state.')
                elif 'live' in out:
                    out = "0"
                else:
                    logging.error('NVMe device state indicates error: {0}'.format(out))
                    out = "1"

        return out

    def _get_ufs_bsg_path(self):
        """Find and return the UFS BSG device path, or None if not found."""
        bsg_paths = ["/dev/ufs-bsg0", "/dev/bsg/ufs-bsg0"]
        for path in bsg_paths:
            res, out = self.shell('ls {0}'.format(path))
            if res == 0 and 'No such file' not in out:
                logging.info("Found UFS BSG device at {0}".format(path))
                return path
        logging.warning("No UFS BSG device found for lsufs")
        return None

    def get_pa_tfs_fec_error_count(self, test_path=None):
        """Read PA_TFS_FECErrorCount via lsufs if UniPro >= 3.0.
        Returns a dict with 'local' and 'peer' FEC error count values, or None if not applicable."""

        bsg_path = self._get_ufs_bsg_path()
        if bsg_path is None:
            return None

        if test_path is None:
            test_path = self.test_path
        lsufs_path = '{0}/fv_test/lsufs'.format(test_path)

        local_fec_err_cnt = None
        peer_fec_err_cnt = None

        # Check local end UniPro version via PA_LocalVerInfo (0x15A9)
        res, out = self.shell('{0} uic --get -i 0x15A9 --local --RX --lane 1 -d {1}'.format(lsufs_path, bsg_path))
        if res != 0:
            logging.warning("Failed to read local UniPro version")
        else:
            match = re.search(r'=\s*0[xX]([0-9a-fA-F]+)', out)
            if match is None:
                logging.warning("Failed to parse local UniPro version from: {0}".format(out))
            else:
                local_ver_info = int(match.group(1), 16)
                local_unipro_ver = local_ver_info & 0xF
                logging.info("PA_LocalVerInfo (local) = 0x{0:04x}".format(local_ver_info))
                if local_unipro_ver >= 7:
                    res, out = self.shell('{0} uic --get -i 0x15C3 --local --RX --lane 1 -d {1}'.format(lsufs_path, bsg_path))
                    if res != 0:
                        logging.warning("Failed to read PA_TFS_FECErrorCount (local)")
                    else:
                        match = re.search(r'=\s*0[xX]([0-9a-fA-F]+)', out)
                        if match is None:
                            logging.warning("Failed to parse PA_TFS_FECErrorCount (local) from: {0}".format(out))
                        else:
                            local_fec_err_cnt = int(match.group(1), 16)
                            logging.info("PA_TFS_FECErrorCount (local) = {0}".format(local_fec_err_cnt))
                else:
                    logging.debug("PA_LocalVerInfo (local) {0} < 7, skip local PA_TFS_FECErrorCount".format(local_unipro_ver))

        # Check peer end UniPro version via PA_LocalVerInfo (0x15A9) with --peer
        res, out = self.shell('{0} uic --get -i 0x15A9 --peer --RX --lane 1 -d {1}'.format(lsufs_path, bsg_path))
        if res != 0:
            logging.warning("Failed to read peer UniPro version")
        else:
            match = re.search(r'=\s*0[xX]([0-9a-fA-F]+)', out)
            if match is None:
                logging.warning("Failed to parse peer UniPro version from: {0}".format(out))
            else:
                peer_ver_info = int(match.group(1), 16)
                peer_unipro_ver = peer_ver_info & 0xF
                logging.info("PA_LocalVerInfo (peer) = 0x{0:04x}".format(peer_ver_info))
                if peer_unipro_ver >= 7:
                    res, out = self.shell('{0} uic --get -i 0x15C3 --peer --RX --lane 1 -d {1}'.format(lsufs_path, bsg_path))
                    if res != 0:
                        logging.warning("Failed to read PA_TFS_FECErrorCount (peer)")
                    else:
                        match = re.search(r'=\s*0[xX]([0-9a-fA-F]+)', out)
                        if match is None:
                            logging.warning("Failed to parse PA_TFS_FECErrorCount (peer) from: {0}".format(out))
                        else:
                            peer_fec_err_cnt = int(match.group(1), 16)
                            logging.info("PA_TFS_FECErrorCount (peer) = {0}".format(peer_fec_err_cnt))
                else:
                    logging.debug("PA_LocalVerInfo (peer) {0} < 7, skip peer PA_TFS_FECErrorCount".format(peer_unipro_ver))

        if local_fec_err_cnt is None and peer_fec_err_cnt is None:
            return None

        return {'local': local_fec_err_cnt, 'peer': peer_fec_err_cnt}

    def flash_main_partition_size(self):
        ''' Get the main partition size '''

        res = -1
        out = self.get_bootdevice_type()
        if 'ufs' in out:
            res, out = self.cat('/sys/bus/scsi/devices/0:0:0:0/block/sda/size')
        elif 'nvme' in out:
            ctrl = self._get_nvme_controller()
            if ctrl != None:
                if self.build_type != BUILD_TYPE_LC:
                    res, out = self.cat('/sys/block/{0}n1/size'.format(ctrl))
                else:
                    res, out = self.run_command_line_LC('cat /sys/block/{0}n1/size'.format(ctrl))
        elif 'emmc':
            if self.build_type != BUILD_TYPE_LC:
                res, out = self.cat('/sys/block/mmcblk0/size')
            else:
                res, out = self.run_command_line_LC('cat /sys/block/mmcblk1/size')

        if res != 0:
            size = 0
            logging.error('Failed to get the partition size')
        else:
            size = int(out)

        size = size * 512

        return size

    def hw_platform(self):
        ''' Gets if any error happened in flash. '''
        if self.build_type != BUILD_TYPE_LC:
            res, out = self.cat('/sys/devices/soc0/hw_platform')
        else:
            res, out = self.run_command_line_LC('cat /etc/lsb-release')
            if ('CHROMEOS_RELEASE_BOARD' in out):
                res1 = (str(out).split(('CHROMEOS_RELEASE_BOARD' + "="))[1]).split("\n")[0]
                out = res1
        if res != 0:
            out = "UNKNOWN"
            logging.error('Failed to get the hardware platform.')
        return out

    def soc_serial(self):
        ''' Gets if any error happened in flash. '''
        res, out = self.cat('/sys/devices/soc0/serial_number')
        if res != 0:
            out = "UNKNOWN"
            logging.error('Failed to get the MSM/APQ Serial number.')

        return out

    def soc_machine(self):
        ''' Gets if any error happened in flash. '''
        res, out = self.cat('/sys/devices/soc0/machine')
        if res != 0:
            out = "UNKNOWN"
            logging.error('Failed to get the MSM/APQ machine.')
        return out

    def soc_revision(self):
        ''' Gets if any error happened in flash. '''
        res, out = self.cat('/sys/devices/soc0/revision')
        if res != 0:
            out = "UNKNOWN"
            logging.error('Failed to get the MSM/APQ revision.')
        return out

    def data_partition(self):
        ''' Gets the size of FS on test path '''
        disk_name = "NONE"
        disk = []

        # It is possible that df command will fail, it is observed in LE targets.
        # Disabling exception before running the command.
        self.exception_on_command (False)
        result, out = self.shell("df -Pk {}".format(self.test_path))
        self.exception_on_command (True)
        if result == 0 and out:
            line = out.split("\n")
            disk = line[1].split()
            self.mount = disk[0]
            if "/dev/disk/by-partlabel/rootfs" in disk[0] or "/dev/block/bootdevice/by-name/userdata" in disk[0]:
                res, out = self.shell("readlink -f {}".format(disk[0]))
                if res == 0 and out:
                    disk_name = out.split("/")[-1]
            elif disk[0] == "overlay":
                disk_name = disk[0]
            else:
                disk_name = disk[0].split("/")[-1]

        # For recent LE targets, data partitions are mounted over overlay partition
        # If the disk_name is overlay then we need to find the block device where it is mounted.
        # We can use proc FS to get mount points and then parse for overlay.
        if disk_name == "overlay":
            result, out = self.shell("cat /proc/mounts | grep overlay")
            lines = out.split("\n")
            for line in lines:
                str = line.split()[1]
                if str == '/overlay':
                    disk_name = line.split()[0].split("/")[-1]
                    break

        if disk_name != 'NONE':
            self.mount = disk_name + " "
            logging.info("disk_name: %s, disk: %s", disk_name, disk)
            return (disk_name,disk[1])

        return ('NONE', 'NONE')

    def data_partition_size(self, name):
        ''' Gets the /data/ partition size '''
        result, build_type = self.get_buildtype()
        if self.bootdevice == "emmc" and build_type == BUILD_TYPE_LC:
            path = "/sys/block/mmcblk1/" + name + "/size"
        elif self.bootdevice == "emmc":
            path = "/sys/block/mmcblk0/" + name + "/size"
        elif self.bootdevice == "ufs":
            if re.search(r'\d{2}$', name):
                disk = name[:-2]
            else:
                disk = name[:-1]
            path = "/sys/block/" + disk + "/" + name + "/size"
        elif self.bootdevice == "nvme":
            # NVMe partitions are named like "nvme0n1p24"; the parent block
            # device is the namespace "nvme0n1" (strip the "p<N>" suffix).
            match = re.match(r'(nvme\d+n\d+)p\d+$', name)
            if match:
                disk = match.group(1)
            else:
                disk = name
            path = "/sys/block/" + disk + "/" + name + "/size"
        res, size = self.cat(path)
        return size

    def mount_quirks(self):
        ''' Check if debugfs is mounted '''
        self.exception_on_command(False)
        result, out = self.shell("cat /proc/mounts | grep debugfs")
        self.exception_on_command(True)

        if "debugfs" not in out:
            logging.info('Mounting Debugfs.')
            self.exception_on_command(False)
            result, out = self.shell("mount -t debugfs debugfs /sys/kernel/debug")
            self.exception_on_command(True)
            if result != 0:
                return 1

        # In recent LE SPs, data partition is mounted with noexec option.
        # check if it is set and remove it to run flashval.
        # Also, if the partition is ext4, ensure discard is enabled.
        result, out = self.shell("cat /proc/mounts")
        lines = out.split("\n")

        for line in lines:
            if self.mount != 'NONE' and self.mount in line:
                if "noexec" in line:
                    result, out = self.shell("mount -o remount,exec " + self.mount)
                    if result != 0:
                        logging.error("Remount failed with exec flag on " + self.mount + " mountpoint")
                        return 1
                    logging.info("Remounted " + self.mount + " with exec option")
                if "ext4" in line and "discard" not in line:
                    logging.error("Partition " + line.split()[1] + " is mounted as ext4 without the discard option; Test cannot continue!")
                    return 1

        return 0
