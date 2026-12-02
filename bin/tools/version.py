"""
Compare the flashval version in the python file with the one in the main.c file.
"""
import logging

log_level=logging.DEBUG
logging.basicConfig(format='[%(asctime)-15s] %(levelname)s:File:%(filename)s:%(lineno)d %(message)s', level=log_level)

def find_version_file(path, version_string, split_value):
    version = None
    with open(path) as f:
        lines = f.readlines()
        for l in lines:
            if version_string in l:
                parts = l.split(split_value)
                ver = parts[-1].strip()
                # Remove the quotes around the version number
                version = ver.lstrip('"').lstrip("'").rstrip('"').rstrip("'")
                break
    return version


def flashval_version():
    frame_py = "./adbscripts/fv_framework.py"
    py_ver = find_version_file (frame_py, "process_version", "=")
    if py_ver == None:
        logging.error ("Failed to find version in {0}".format(frame_py))
        return None
    main_c = "./frame/main.c"
    c_ver = find_version_file (main_c, " FLASHVAL_VERSION ", " ")
    if c_ver == None:
        logging.error ("Failed to find version in {0}".format(main_c))
        return None

    if py_ver != c_ver:
        logging.error("Python version and target executable versions should be the same but are different.")
        logging.error("Version {0} in python file {1}.".format(py_ver, frame_py))
        logging.error("Version {0} in target executable file {1}.".format(c_ver, main_c))
        return None
    return py_ver


if __name__ == "__main__":
    ver = flashval_version()
    if ver == None:
        exit(-1)
    print("Flashval version {0}".format(ver))
    exit(0)
