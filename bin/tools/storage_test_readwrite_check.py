'''
Checks if any of the tests file is calling a read/write API directly.
'''

import os
import logging
import re
import sys

skip_file_list = ['./frame/main_fill_disk.c',
                  './frame/device_state.c',
                  './frame/io_sum.c']

def print_error(line):
    sys.stdout = sys.stderr
    print (line)

def check_file_for_readwrite(file_path):
    line_num = 0
    num_of_ban = 0
    with open(file_path) as f:
        for line in f:
            line_num = line_num + 1
            if re.search("[ \t]read *\(", line):
                print_error("{0}:{1}: error: contains read(), use storage_read() instead.".format(file_path, line_num))
                logging.warning("LINE {0}: {1}".format(line_num, line))
                num_of_ban = num_of_ban + 1
            if re.search("[ \t]write *\(", line):
                print_error("{0}:{1}: error: contains write(), use storage_write() instead.".format(file_path, line_num))
                logging.warning("LINE {0}: {1}".format(line_num, line))
                num_of_ban = num_of_ban + 1
    return num_of_ban


if __name__ == "__main__":
    logging.info("This script will check if c files contain a read() or write() call.")
    #logging.info("{0}".format(os.pwd()))
    num_of_ban = 0
    for parent, directory, files in os.walk ("./frame/"):
        for f in files:
            full_path = os.path.join(parent, f).lower()
            if full_path in skip_file_list:
                logging.info("Skipping {0}".format(full_path))
            elif full_path.endswith(".c") or full_path.endswith(".cpp"):
                count = check_file_for_readwrite(full_path)
                num_of_ban = num_of_ban + count
    if num_of_ban != 0:
        logging.warning("Found {0} use of read() or write(), use storage_read() or storage_write() instead to account the number of bytes transfered to UFS and correctly compute the error rate.".format(num_of_ban))
    else:
        logging.info("Checks for use of read() and write() passed")
    exit(num_of_ban)


