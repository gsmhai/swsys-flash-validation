import basetest
import datetime
from adbdevice.adbdevice import Adb
import fv_c_test
import fv_reboot_btn
import fv_reboot_am
import fv_factory_reset
import logging
import csv
import os
import errno
import fv_reboot_cmd
import re
import fv_ufs_eom
import importlib.util

def mkdir_try(path):
    try:
        os.makedirs(path)
    except OSError as exception:
        if exception.errno != errno.EEXIST:
            raise

class DeviceMetadata(object):
    process_version = '1.7.9'
    report_version = '1.9'
    report_format = 'csv'
    baseband = 'UNKNOWN' #APQ/MSM
    build = 'UNKNOWN' #LA/LE
    product_model = 'UNKNOWN' #8998, 8996, 8953
    serialno = 'UNKNOWN'
    build_description = 'UNKNOWN'
    uname = 'UNKNOWN'
    board_temperature = 'UNKNOWN'
    boot_device = 'UNKNOWN'
    flash_vendor = 'UNKNOWN'
    flash_model = 'UNKNOWN'
    flash_rev = 'UNKNOWN'
    date = 'UNKNOWN'
    soc_serial = 'UNKNOWN'
    soc_model = 'UNKNOWN vUKNOWN'
    hw_platform = 'UNKNOWN'
    main_partition_size_gb = 'UNKNOWN'
    data_partition_size_blocks = 'UNKNOWN'
    data_partition_name = 'UNKNOWN'
    fs_size = 'UNKNOWN'
    total_test_time = 'UNKNOWN'

    metadata_valid = False

    def __init__(self):
        #self.update(date);
        return

    def update(self, date, adb, QLI_target = 0, test_path = '/data'):
        if self.metadata_valid == True:
            return

        self.metadata_valid = True
        self.date = date
        self.QLI_target = QLI_target
        self.test_path = test_path

        adb.exception_on_command (False)

        res, self.build = adb.get_buildtype()
        if(self.build == 'LA'):
            res, self.product_model = adb.getprop("ro.product.model")
            res, self.serialno = adb.getprop("ro.serialno")
            res, self.build_description = adb.getprop("ro.build.description")
        elif (self.build == 'LC'):
            res, self.product_model = adb.get_prop_proc("CHROMEOS_RELEASE_BOARD")
            res, self.serialno = adb.get_serial_number()
            res, self.build_description = adb.get_prop_proc("CHROMEOS_RELEASE_DESCRIPTION")
        else:
            res, self.product_model = adb.getprop("ro.product.name")
            res, self.serialno = adb.get_prop_proc("androidboot.serialno")
            res, self.build_description = adb.getprop("ro.build.version.release")


        if self.build != 'LC':
            res, self.board_temperature = adb.board_temperature()
            res, self.baseband = adb.get_baseband()

        if self.build == 'LC':
            res, self.baseband = adb.get_prop_proc("CHROMEOS_RELEASE_BOARD")

        res, uname = adb.shell('uname -a')
        self.uname = uname.rstrip()

        self.boot_device = adb.get_bootdevice_type()
        res, self.flash_vendor = adb.flash_vendor()
        res, self.flash_model = adb.flash_model()
        res, self.flash_rev = adb.flash_rev()
        self.soc_serial = adb.soc_serial()
        machine = adb.soc_machine()
        revision = adb.soc_revision()
        self.soc_model = "{0} v{1}".format(machine, revision)
        self.hw_platform = adb.hw_platform()

        if (self.QLI_target):
            if (self.product_model == ""):
                self.product_model = self.soc_model
            if (self.serialno == ""):
                self.serialno = self.soc_serial

        self.main_partition_size_gb = "{0}".format(adb.flash_main_partition_size() / (1024.0*1024.0*1024.0))
        if self.build != 'LA':
            self.data_partition_name, self.fs_size = adb.data_partition()
            self.data_partition_size_blocks = "{0}".format(adb.data_partition_size(self.data_partition_name))
        adb.exception_on_command (True)
        return

class FVFrame(object):
    def __init__(self, adb, start_time = None, output_dir = 'out', keep_run = 0, QLI_target = 0, test_path = '/data'):
        self.adb = adb
        adb.wait_for_ui()
        self.metadata = DeviceMetadata()
        if start_time == None:
            start_time  = datetime.datetime.now()
        self.start_time = start_time
        start_time_str = start_time.strftime('%Y-%m-%d_%H%M%S')
        self.QLI_target = QLI_target
        self.test_path = test_path
        self.metadata.update(start_time_str, adb, QLI_target,test_path)

        self.outdir = output_dir
        self.keep_run = keep_run
        self.all_tests = []
        meta = self.metadata
        self.file_id_str = '_{1}_{2}C_{3}_{4}'.format(self.outdir, meta.flash_model, meta.board_temperature, self.adb.serial, start_time_str)


    def add_test(self, test):
        self.all_tests.append(test)

    def run(self):
        self.adb.root()
        if self.metadata.product_model == 'Dialga':
            self.adb.shell("am broadcast -a com.google.android.clockwork.action.TEST_MODE")
            self.adb.shell("am broadcast -a com.google.android.clockwork.action.SKIP_TUTORIAL")

        for t in self.all_tests:
            t.run()
            self.generate_report()
            t_results = t.get_results()
            for res in t_results:
                if "fail" in res.status.lower() and self.keep_run == False:
                    file_name = '{0}/dmesg_fail{1}.log'.format(self.outdir, self.file_id_str)
                    self.adb.dmesg(file_name)
                    file_name = '{0}/logcat_fail{1}.log'.format(self.outdir, self.file_id_str)
                    self.adb.logcat(file_name)

                    logging.error('Validation step {0} failed'.format(res.id_str))
                    return

    def generate_report(self):
        all_tests = self.all_tests
        meta = self.metadata

        file_name = '{0}/report{1}.csv'.format(self.outdir, self.file_id_str)
        logging.debug('Generating test report at {0}'.format(file_name))
        csvfile = open (file_name, 'w+')
        csvwriter = csv.writer(csvfile, lineterminator='\n')
        csvwriter.writerow(['process version', meta.process_version])
        csvwriter.writerow(['report version', meta.report_version])
        csvwriter.writerow(['report format', meta.report_format])
        csvwriter.writerow(['build type', meta.build])
        csvwriter.writerow(['baseband', meta.baseband])
        csvwriter.writerow(['product model', meta.product_model])
        csvwriter.writerow(['serialno', meta.serialno])
        csvwriter.writerow(['build description', meta.build_description])
        csvwriter.writerow(['uname', meta.uname])
        csvwriter.writerow(['board temperature', meta.board_temperature])
        csvwriter.writerow(['boot device', meta.boot_device])
        csvwriter.writerow(['flash vendor', meta.flash_vendor])
        csvwriter.writerow(['flash model', meta.flash_model])
        csvwriter.writerow(['flash rev', meta.flash_rev])
        csvwriter.writerow(['main partition size GiB', meta.main_partition_size_gb])
        csvwriter.writerow(['date', meta.date])
        csvwriter.writerow(['soc model', meta.soc_model])
        csvwriter.writerow(['soc serial', meta.soc_serial])
        csvwriter.writerow(['hardware platform', meta.hw_platform])
        now = datetime.datetime.now()
        elapsed = now - self.start_time
        csvwriter.writerow(['total seconds elapsed', elapsed.total_seconds()])

        status = "PASS"
        for t in all_tests:
            t_results = t.get_results()
            for res in t_results:
                if "fail" in res.status.lower():
                    status = "FAIL"
        csvwriter.writerow(['result', status])

        header = ['test_id',
                  'result_id',
                  'version',
                  'description',
                  'units',
                  'minimum',
                  'maximum',
                  'value',
                  'stdev',
                  'num_samples',
                  'test_ran',
                  'duration_sec',
                  'status']
        csvwriter.writerow(header)

        for t in all_tests:
            logging.debug("Getting the results for test")
            t_results = t.get_results()
            for res in t_results:
                test_ran = 'Yes' if int(res.test_ran) == 1 else 'No'
                row = [res.id_str,
                       res.result_id,
                       res.version,
                       res.description,
                       res.units,
                       res.minimum,
                       res.maximum,
                       res.value,
                       res.stdev,
                       res.num_samples,
                       test_ran,
                       res.duration_sec,
                       res.status]
                csvwriter.writerow(row)

        csvfile.close()


def run(serial = None, output_dir = 'out', log_level=logging.DEBUG, ip_address = None,
         Flashval_LC = 0, keep_run = 0,  QLI_target = 0, test_path = '/data'):
    start_time  = datetime.datetime.now()
    start_time_str = start_time.strftime('%Y-%m-%d_%H%M%S')
    if serial == None:
        log_name = '{0}/all_test_pylog_{1}.log'.format(output_dir, start_time_str)
    else:
        log_name = '{0}/all_test_pylog_{1}_{2}.log'.format(output_dir, serial, start_time_str)

    mkdir_try(output_dir)
    logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=log_level)
    root_log = logging.getLogger()
    log_format = logging.Formatter(u'[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s')

    fhandle = logging.FileHandler(log_name)
    fhandle.setFormatter(log_format)
    root_log.addHandler(fhandle)
    if Flashval_LC != 0 and ip_address == 0:
        logging.warning("Please give Ip_address to run flashval on Linux Chrome")

    if ip_address == 0 or Flashval_LC == 0:
        adb = Adb(serial, ip_address, Flashval_LC, QLI_target, test_path)
    else:
        adb = Adb(serial, ip_address, Flashval_LC)

    if adb.get_bootdevice_type() == 'ufs':
        for lib in ("pandas", "seaborn", "matplotlib"):
            if importlib.util.find_spec(lib) is None:
                logging.error(f"Missing required library: {lib}")
                return

    fv = FVFrame(adb, start_time, output_dir, keep_run, QLI_target, test_path)
    fv.add_test(fv_c_test.FVCtest(fv, QLI_target, test_path))
    fv.add_test(fv_ufs_eom.FVEOMtest(fv))
    if fv.metadata.build == 'LA':
        fv.add_test(fv_reboot_am.RebootActivityManager(fv))

        # the two Factory Data resets tests below were replaced by discard test.
        # fv.add_test(fv_factory_reset.FactoryResetTestSmall(fv))
        # fv.add_test(fv_factory_reset.FactoryResetTest(fv))

        # Don't uncomment, left here as placeholder in case RebootActivityManager does not work
        # fv.add_test(fv_reboot_btn.RebootTestBtn(fv))

        # Run the factory reset once to resize user data to max size.
        # The userdata image is of fixed size, factory reset will grow userdata file system to the partition size.
        resize_data = fv_factory_reset.FactoryResetTestSmall(fv, size_mb = 1, iterations = 1)
        resize_data.run()

        if fv.metadata.product_model == 'Dialga':
            adb.shell("am broadcast -a com.google.android.clockwork.action.TEST_MODE")
            adb.shell("am broadcast -a com.google.android.clockwork.action.SKIP_TUTORIAL")

    else:
        # fs_size is in 1K blocks while data_partition_size_blocks is in 512 bytes block
        # Convert fs_size to 512 bytes blocks by multiplying it with 2

        fv.metadata.fs_size = float(fv.metadata.fs_size) * 2
        res = fv.metadata.fs_size/float(fv.metadata.data_partition_size_blocks)

        ''' if partition size is less than 90% '''
        if res < 0.9:
            logging.warning("The FS in test folder has a size of {0} but partition size is {1}".format(fv.metadata.fs_size,fv.metadata.data_partition_size_blocks))
            logging.warning("Please follow the steps in README to increase"
                            " the FS size for this partition and re-run the"
                            " test")
            logging.warning("Please look for 'Pre-requisite for LE builds' in"
                            " README")
            return
        if (fv.metadata.build != 'LC'):
          fv.add_test(fv_reboot_cmd.RebootCommand(fv))
          fv_reboot_cmd.RebootCommand(fv).do_single_reboot()
        else:
          fv.add_test(fv_reboot_cmd.RebootCommand_LC(fv))

    # Execute mount quirks
    ret = adb.mount_quirks()
    if ret != 0:
        return

    fv.run()
    fv.generate_report()

if __name__ == "__main__":
    run()


