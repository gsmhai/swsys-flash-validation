import fv_framework
import sys
import logging


if __name__ == "__main__":

    if sys.version_info[0] <= 2 and sys.version_info[1] < 7:
        logging.warning ("This tool requires on Python 2.7. Most systems have python 2.7 installed, but it is not part of the PATH")
        sys.exit()

    import argparse

    verbose_description = """Run the flash validation framework"""
    parser = argparse.ArgumentParser(description = verbose_description, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('-s', '--serial', type=str, required=False, help='ADB device serial to use for the test.', default = None)
    parser.add_argument('-p', '--path', type=str, required=False, help='Directory path to be used for test execution.', default = '/data')
    parser.add_argument('-o', '--output_dir', type=str, required=False, help='Directory where to place output files. By default the "out" directory will be created in the current working directory.', default = 'out')
    parser.add_argument('-v', '--verbose', type=int, choices=[0,1,2,3,4,5], help='Verbose levels. Higher numbers include lower. For example, 3 means 3,2,1 and 0. 0=Critcal. 1=Error, 2=Warning 3=Info, 4=Debug[Default], 5=Everything', default=4)
    parser.add_argument('-ip', '--ip_address', type=str, help='ip address for LC devices for example 10.242.51.36', default = 0)
    parser.add_argument('-LC', '--Flashval_LC', type=bool, help='Enable code for LC device', default = 0)
    parser.add_argument('-k', '--keep_run', action='store_true', help='keep running the other test when a test fails', default = False)
    parser.add_argument('-Q', '--QLI_target', action='store_true', help='QLI Targets', default = False)
    args = parser.parse_args()
    logg_level = [logging.CRITICAL, logging.ERROR, logging.WARNING, logging.INFO, logging.DEBUG, logging.NOTSET]

    serial= args.serial
    output_dir = args.output_dir
    test_path = args.path
    ip_address = args.ip_address
    Flashval_LC = args.Flashval_LC
    QLI_target = args.QLI_target
    log_level = logg_level[args.verbose]
    keep_run = args.keep_run
    fv_framework.run(serial = serial, output_dir = output_dir, log_level = log_level, ip_address = ip_address,
                      Flashval_LC = Flashval_LC, keep_run = keep_run, QLI_target = QLI_target, test_path = test_path)
