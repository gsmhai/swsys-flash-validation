Flash Validation
================

OVERVIEW
--------

This project constitutes of scripts and C source code to automate validating
flash storage parts (eMMC and UFS). There are two types of tests:

- Python Scripts: Test that need to retain states when the device can't.
  For example Factory Reset.
- C Source: Test that validate features of the storage part by calling APIs
  available in Linux.

Some of the tests are:
- Verify no errors (0): Verifies if there were no storage errors before the
  other tests are run. Error in this test means the storage driver reported
  an error before starting the test, typically means storage error during
  bootup. This is a simple test and can be used as a template for new tests.
- RPMB Concurrency (1): Verify IO operations on RPMB while concurrently doing
  regular IO.
- Clock scaling with Reads (2): Verify the flash device properly handles
  changing the speed of the clocks.
- Clock Gating (3): Verify that the processor (APQ) is capable of turning on
  and off the clock. The purpose of this test is to verify that the device is
  capable to enter and exit hibernate. Some targets have auto-hibernate which
  makes it harder to know if the device is in hibernate or not. When the
  clock is gated, we are guaranteed that hibernate happened.
- Flash Suspend (4): Verify the flash device can be suspended and brought out
  of suspend.
- Performance (5): Run throughput measurements. Measurements are done on IO
  for a file that fills most of the user partition. This test will fill the
  file system. The last step is delete/unmap the data written and
  concurrrently do reads. For more details about the benchmarks check the
  TAMIO project.
- Read Disturb XBL/SBL (6): Read the XBL/SBL partition many times. The data
  should remain constant and not get corrupted. This partition usually is
  marked as enhanced.
- Read Disturb Boot (7): Read the Boot partition many times. The data
  should remain constant and not get corrupted. This partition shouldn't be
  marked as enhanced to test a different scenario from Read Disturb XBL/SBL.
- Discard XBL/SBL (8): Verifies the Discard operation on XBL/SBL Backup. The
  test will write some random data, verify the data was written (read back),
  issue a discard, verify the discarded data is is filled with zeros.
- Discard Boot (9): Verifies the Discard operation on apps boot Backup. The
  test will write some random data, verify the data was written (read back),
  issue a discard, verify the discarded data is is filled with zeros.
- Clock scaling with Writes (10): Verify the flash device properly handles
  changing the speed of the clocks. On UFS parts with write booster this
  test will also enable/disable write booster with every clock switch.
- Write Booster Cycles (11): Exercise the write booster feature by writing
  as fast as possible until the write booster buffer is exhausted, then give
  time for the device to flush the write booster buffer. The write-relax
  cycle is repeated many times. The log output will print the throughput
  over time on a csv/table format.
- Eye Monitor test: Plot the eye diagrams for the UFS host contoller side and
  part side. The margin of the eye diagrams should conform to the criteria.
- Reboot test [Python]: Reboot the device and make sure the driver does not
  report errors.

Python Version Requirements
---------------------------
Flashval requires Python 3.9 or later to run

How to use
----------

To run the full suite of flash validation tests do:

    python adbscripts/run_fv.py

The C source code pre-built binaries can be found at:

    ./libs/<build type>/<architecture>/flashval


Command line options
--------------------
    usage: run_fv.py [-h] [-s SERIAL] [-o OUTPUT_DIR]

    Run the flash validation framework

    optional arguments:
      -h, --help            show this help message and exit
      -s SERIAL, --serial SERIAL
                          ADB device serial to use for the test.
      -o OUTPUT_DIR, --output_dir OUTPUT_DIR
                          Directory where to place output files. By default
                          the "out" directory will be created in the current
                          working directory.
      -LC Flashval_LC, --LC Enable/Disable(1/0)
                          Enable the test for LC device.
      -ip ip_address, --ip <ip address of the device>
                          To pass IP address of the LC device, on LC device
			  we are connecting through device IP address as ADB
			  calls not applicable on LC device.
      -p <TEST_DIR>, --path <TEST_DIR>
                          Directory where to push flashval binary for excuting
			  the test. By default, it is pushed to "/data".
      -Q, --QLI_target
			  Use this flag when testing on QLI targets.

How to Build
------------

Building is only supported for Linux hosts. To build:
  1.  Change the path to the Linaro Toolchain path in 'aarch32.scons' and
      'aarch64.scons'.
  2.  Run 'scons' in the main directory.

The message error message below indicates the android NDK isn't available in
the default path. Download the NDK from android.com
(https://developer.android.com/ndk/downloads/index.html), extract it and change
the path in ./make_android_bin.sh to where NDK resides.

    ERROR: NDK Build path not set correctly. Update NDK path in ./make_android_bin.sh to build android binaries

Direct link to NDK: https://dl.google.com/android/repository/android-ndk-r21e-linux-x86_64.zip

process_version and target executable version
---------------------------------------------
The python script fv_framework.py contains the version of the tool in the field
process_version. This version should match with the version running on target
defined in FLASH_VERSION. The version of the host tool can have new minor minor
revisions without needing to update the target executable. When the target
executable is updated the host side tool should also be updated.

Pre-requisite for LE builds
---------------------------

If the test exits with a warning:
"The FS in /data/ has a size of <> but data partition is <>"

Please do the following:
Getting resize2fs:
----------------------
Check in system partition for e2fsck and resize2fs.
On most builds it should be present.

If resize2fs is not present, please try:
Clone - https://git.kernel.org/pub/scm/fs/ext2/e2fsprogs.git/
Cross-compile it to get resize2fs

OR

E2sprogs recipe from Yocto upstream provides resize2fs.
Adding IMAGE_INSTALL += "e2fsprogs-resize2fs" to image inc
file will help to get it as part of image.

  Method 1:
  ---------
	1. adb reboot recovery
		If this fails, please reboot & try the below steps.
	2. adb push \\path\to\resize2fs /tmp/resize2fs
	   Locally, it can be found @ \\lab8494\Dropbox\asd\pvl-images
	3. adb shell
	4. chmod +x /tmp/resize2fs
	5. df -h
	   Note the /data partition Size
	   Find the Physical partition name
	  e.g.
	   ls -l /dev/block/bootdevice/by-name/ | grep data
	   lrwxrwxrwx. 1 root root 15 Jan  1  1970 userdata -> /dev/mmcblk0p49

	6. umount /data
	7. resize2fs -f /dev/<partition name> (mmcblk0p* for eMMC & sd* for ufs)
	8. df -h
	   Verify that the /data partition size has increased
	10. If you see an error/warning asking to run e2fsck, please do so.
		If you don't see e2fsck, please use fsck.
	   Please use the same command suggested in the error.
	   Goto step-7.
	11. adb reboot
	Run pvl again.

   Method 2 (Convenient, if you're compiling the image):
   ---------
   1. Please sync the build on which the test is to be done
   2. Change the USERDATA_SIZE_EXT4 in meta-qti-bsp/conf/machine/include/apq8017.
      inc to the partiton size. Please make sure to keep this size less than the
	  actual physical partition size.
	  Find the physical partition name:
	  --------------------------------
	  e.g.
	   ls -l /dev/block/bootdevice/by-name/ | grep data
	   lrwxrwxrwx. 1 root root 15 Jan  1  1970 userdata -> /dev/mmcblk0p49

	  Find the physical partition size:
	   'cat /sys/block/mmcblk0/mmcblk0p49/size' - will give the size in blocks
	   multiply it by 512 to get the size in bytes.

	   Substract 10240 from that size and assign that to USERDATA_SIZE_EXT4
	3. Compile the build & you should have a larger userdata image.

Flash Validation on Linux Chrome (LC)
------------------------------------

1. Please check device ip is up or not.
2. Please pass Ip address while running run_fv.py script and Enable Linux Chrome flag while
   running run_fv.py.
3. The below test cases not applicable on Linux Chrome:
   - *Clock scaling*: Linux Chrome driver does not support clock scaling.
   - *RPMB*: RPMB is not supported in Linux Chrome.
   - *Read qboot*: There is no sbl/xbl on eMMC in Linux Chrome. SPI-NOR have coreboot image and
     all the boot related stuff in LC and eMMC have only kernel related stuff in LC).
   - *Discard XBL*: Not applicable. No XBL in eMMC.
   - *Clock scaling with Writes*: Linux Chrome driver does not support clock scaling.
   - *Write Booster Cycles*: LC is eMMC only, write booster is for UFS.
4. Install plink version 0.76 and pscp to Run the flashval on LC device.
5. Copy modem_fsg file to mmc boot partition to test FSG test case using below steps before starting
   the test every time:
	echo 0 > /sys/block/mmcblk1boot0/force_ro
	sudo dd if=/var/lib/rmtfs/boot/modem_fsg of=/dev/mmcblk1boot0 bs=512 count=1707
   Note: In LC we don't have separate partition to store FSG file so we are storing FSG in eMMC boot
   partition.

Requirements for the eye monitor test
------------------------------------

1. To run this test, you must have Python 3.9 or a later version.
2. Install the following libraries:
    ```
    python -m pip install matplotlib

    python -m pip install pandas
    
    python -m pip install seaborn
    ```

Getting Linaro Toolchain
------------------------

 Download Linaro Toolchain from below mentioned link and follow the procedure to add the path
 in respective machine specific scons file.

 For 32-bit target:
 https://releases.linaro.org/components/toolchain/binaries/latest-7/arm-linux-gnueabihf/gcc-linaro-7.5.0-2019.12-x86_64_arm-linux-gnueabihf.tar.xz

 For 64-bit target:
 https://releases.linaro.org/components/toolchain/binaries/latest-7/aarch64-linux-gnu/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu.tar.xz

 Method:
 1. Download tar file from above mentioned link and format of the file(tar.xz).
 2. Copy tar file in local workspace and unzip it using below command,

        tar -xvf <filename>.tar

   It will untar the file creating a folder with the same name in working directory.
 3. Goto Flashval directory,
    For 32-bit,
    Open aarch32.scons file, under 32-bit environtment add the toolchain binary path as mentioned in below example,
        path = ["/<workspace_path>/gcc-linaro-7.5.0-2019.12-x86_64_arm-linux-gnueabihf/bin", '/bin', "/usr/bin"]

    Similarly for 64-bit,
    Open aarch64.scons file, under 64-bit environtment add the toolchain binary path as mentioned in below example,
        path = ["/<workspace_path>/gcc-linaro-7.5.0-2019.12-x86_64_aarch64-linux-gnu/bin", '/bin', "/usr/bin"]

 NOTE: The filename mentioned above for downloading can have change in version.

Failures and Cause
------------------

See http://qwiki.qualcomm.com/quic/Core_Drivers/BSP/Storage/PVL
