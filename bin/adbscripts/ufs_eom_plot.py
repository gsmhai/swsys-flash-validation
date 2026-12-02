# Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
# SPDX-License-Identifier: BSD-3-Clause-Clear

import sys
import pdb
import csv
import re
import os
import pandas as pd
import seaborn as sns
import numpy as np
import matplotlib.pyplot as plt
import matplotlib.patches as patches
import matplotlib.colors as mcolors
from matplotlib.colors import ListedColormap

# Per M-PHY SPEC V5.0, eye width is 0.3UI for Gear-5
T_EYE_HS_G5_RX = 0.3
# Per M-PHY SPEC V5.0, eye width is 0.48UI for Gear-4
T_EYE_HS_G4_RX = 0.48
# Per M-PHY SPEC V5.0, eye height is 60mV for Gear-5
V_DIF_AC_HS_G5_RX = 30
# Per M-PHY SPEC V5.0, eye height is 80mV for Gear-4
V_DIF_AC_HS_G4_RX = 40

# Per M-PHY SPEC V6.0, eye width is 0.45UI for Gear-5
T_EYE_HS_G5_RX_V6 = 0.45
# Per M-PHY SPEC V6.0, eye width is 0.48UI for Gear-4
T_EYE_HS_G4_RX_V6 = 0.48
# Per M-PHY SPEC V6.0, eye height is 120mV for Gear-5
V_DIF_AC_HS_G5_RX_V6 = 60
# Per M-PHY SPEC V6.0, eye height is 80mV for Gear-4
V_DIF_AC_HS_G4_RX_V6 = 40
# Per M-PHY SPEC V6.0, eye width is 0.24UI for Gear-6
T_EYE_HS_G6_RX_V6 = 0.24
# Per M-PHY SPEC V6.0, eye height is 50mV for Gear-6
V_DIF_AC_HS_G6_RX_V6 = 25
INVALID_ERROR_COUNT = 999

class ufs_eye_monitor_plot(object):
    def __init__(self):
        self.file_name = None
        self.fd = None
        self.file_data = None
        self.match_line_list = ['lane', 'timing', 'voltage', 'error count']
        self.single_lane_eom_pass = True
        self.single_lane_eom_skip_result = False
        self.pam4_eye_type = None

    def string_to_number(self, str_val):
        if str_val[0] == '-':
            num = int(str_val[1:].split(',')[0])
            num *= -1
        else:
            num = int(str_val.split(',')[0])
        return num

    def open_file(self, filename):
        self.file_name = filename
        self.fd = open(self.file_name, 'r')
        self.file_data = self.fd.readlines()

        self.lane0_data = dict()
        self.lane1_data = dict()
        self.timing_max_steps = 0
        self.timing_max_offset = 0
        self.timing_step = 0
        self.voltage_max_steps = 0
        self.voltage_max_offset = 0
        self.voltage_step = 0
        self.lane0_voltage_min = None
        self.lane0_voltage_max = None
        self.lane1_voltage_min = None
        self.lane1_voltage_max = None
        self.lane_list = []
        self.eom_pass = []
        self.lane0_timing_list = []
        self.lane0_timing_list_adj = []
        self.lane0_timing_list_set = []
        self.lane0_voltage_list = []
        self.lane0_voltage_list_adj = []
        self.lane0_voltage_list_set = []
        self.lane0_error_count_list = []
        self.lane1_timing_list = []
        self.lane1_timing_list_adj = []
        self.lane1_timing_list_set = []
        self.lane1_voltage_list = []
        self.lane1_voltage_list_adj = []
        self.lane1_voltage_list_set = []
        self.lane1_error_count_list = []
        self.lane0_x_len = 0
        self.lane0_y_len = 0
        self.lane0_x_mid = 0
        self.lane0_y_mid = 0
        self.lane1_x_len = 0
        self.lane1_y_len = 0
        self.lane1_x_mid = 0
        self.lane1_y_mid = 0

        # Eye center calculation variables
        self.lane0_eye_center = None
        self.lane1_eye_center = None

        self.bad_data_count = 0
        self.line_no = 0
        self.gear = 0

        self.ufs_version_no = ''
        self.ufs_device_mfr_name = ''
        self.ufs_device_mfr_id = ''
        self.ufs_device_size = ''
        self.ufs_gear = ''
        self.side = ''
        self.unipro_version = ''
        self.pam4_eye_type = None
        self.eqtr_info = ''
        self.vcenter_info = ''

        self.fd.close()

        current_eye_type = None  # tracks the most recently seen PAM4 Eye filtered label
        for line in self.file_data:
            self.line_no += 1
            line_list = line.split()
            if 'TimingMaxSteps' in line and 'TimingMaxOffset' in line:
                assert(line_list[0] == 'TimingMaxSteps')
                assert(line_list[2] == 'TimingMaxOffset')
                self.timing_max_steps = int(self.string_to_number(line_list[1]))
                self.timing_max_offset = int(self.string_to_number(line_list[3]))
                self.timing_step = (self.timing_max_offset * 0.01) / self.timing_max_steps
            if 'VoltageMaxSteps' in line and 'VoltageMaxOffset' in line:
                assert(line_list[0] == 'VoltageMaxSteps')
                assert(line_list[2] == 'VoltageMaxOffset')
                self.voltage_max_steps = int(self.string_to_number(line_list[1]))
                self.voltage_max_offset = int(self.string_to_number(line_list[3]))
                self.voltage_step = (self.voltage_max_offset * 10) / self.voltage_max_steps
            if 'UFS Spec Version:' in line:
                if line_list[4] == 'UFS' and line_list[5] == 'Spec' and line_list[6] == 'Version:':
                    self.ufs_version_no = 'UFS' + line_list[7]
            if 'UFS INQUIRY ID:' in line:
                if line_list[4] == 'UFS' and line_list[5] == 'INQUIRY' and line_list[6] == 'ID:':
                    self.ufs_device_mfr_name = line_list[7]
                    self.ufs_device_mfr_id = line_list[8]
            if 'UFS Total Size:' in line:
                if line_list[4] == 'UFS' and line_list[5] == 'Total' and line_list[6] == 'Size:':
                    self.ufs_device_size = line_list[7] + line_list[8]
            if 'UFS Gear Speed:' in line:
                if line_list[4] == 'UFS' and line_list[5] == 'Gear' and line_list[6] == 'Speed:':
                    self.ufs_gear = '{:s} {:s}'.format(line_list[7], line_list[8])
            if 'UFS UNIPRO version:' in line:
                if line_list[4] == 'UFS' and line_list[5] == 'UNIPRO' and line_list[6] == 'version:':
                    self.unipro_version = line_list[7]
            if 'Side Eye Monitor Start' in line:
                if line_list[0] == 'UFS' and line_list[2] == 'Side' and line_list[3] == 'Eye' and line_list[4] == 'Monitor' and line_list[5] == 'Start':
                    self.side = line_list[1]
            if 'PAM4 Eye filtered:' in line:
                parts = line.split('PAM4 Eye filtered:')
                if len(parts) > 1:
                    eye_type_parsed = parts[1].strip()
                    current_eye_type = eye_type_parsed
                    if self.pam4_eye_type is None:
                        self.pam4_eye_type = eye_type_parsed
                    elif self.pam4_eye_type != eye_type_parsed:
                        # Multiple different eye types found -> this is an 'all' eye file
                        self.pam4_eye_type = 'all'
            if 'PA_TxEQG' in line and 'Setting' in line and 'Tx):' in line:
                # Parse line like: "- - - - PA_TxEQG5Setting (Peer Tx): 0x12"
                parts = line.split('- - - -')
                if len(parts) > 1:
                    self.eqtr_info = parts[1].strip()
            if '- - - -' in line and 'voltage center:' in line:
                # Parse line like: "- - - -voltage center: L0 = 45, L1 = 43"
                # Prefix with the eye type so upper/middle/lower are distinguishable
                parts = line.split('- - - -')
                if len(parts) > 1:
                    vcenter_line = parts[1].strip()
                    if current_eye_type:
                        vcenter_line = current_eye_type + ': ' + vcenter_line
                    if self.vcenter_info:
                        self.vcenter_info += '  ' + vcenter_line
                    else:
                        self.vcenter_info = vcenter_line
            for item in self.match_line_list:
                if item not in line:
                    continue
            if len(line_list) <= 7:
                continue
            if line_list[0] != 'lane' and line_list[2] != 'timing' and line_list[4] != 'voltage' and line_list[6] != 'error' and line_list[7] != 'count':
                continue

            try:
                lane_no = int(line_list[1])
                if lane_no not in self.lane_list:
                    self.lane_list.append(lane_no)
                timing = self.string_to_number(line_list[3])
                voltage = self.string_to_number(line_list[5])
                error_count = self.string_to_number(line_list[8])
                self.gear = int(re.search(r'(?<=HS-G)\d+', self.ufs_gear).group())
            except:
                self.bad_data_count += 1
                print('Error on Line number {:d}: BAD Data.. plese check this below line in the log'.format(self.line_no))
                print(line)
                continue

            if self.gear < 4:
                 print('Unsupported gear {:d}\n'.format(self.gear))
                 return False

            if lane_no == 0:
                key = 't#{:d}#v#{:d}'.format(timing, voltage)
                self.lane0_data[key] = error_count
                if self.lane0_voltage_min is None or voltage < self.lane0_voltage_min:
                    self.lane0_voltage_min = voltage
                if self.lane0_voltage_max is None or voltage > self.lane0_voltage_max:
                    self.lane0_voltage_max = voltage
            elif lane_no == 1:
                key = 't#{:d}#v#{:d}'.format(timing, voltage)
                self.lane1_data[key] = error_count
                if self.lane1_voltage_min is None or voltage < self.lane1_voltage_min:
                    self.lane1_voltage_min = voltage
                if self.lane1_voltage_max is None or voltage > self.lane1_voltage_max:
                    self.lane1_voltage_max = voltage
            else:
                print('wrong lane number on line {:d}'.format(self.line_no))
                return False

        if self.bad_data_count != 0:
            return False
        if self.timing_step == 0:
            print('Missing this line: TimingMaxSteps <>, TimingMaxOffset <>')
            return False
        if self.voltage_step == 0:
            print('Missing this line: VoltageMaxSteps <>, VoltageMaxOffset <>')
            return False
        if self.unipro_version == '':
            print('Missing this line: UFS UNIPRO version: <>')
            return False

        print('-' * 50)
        print('Parsed [{:d}] lines from the log file [{:s}]\n'.format(self.line_no, filename))
        print('-' * 50)
        for lane in self.lane_list:
            # Use actual voltage range from data (may exceed voltage_max_steps when
            # device stores multiple PAM4 eye measurements at absolute voltage positions)
            if lane == 0:
                v_min = self.lane0_voltage_min if self.lane0_voltage_min is not None else -self.voltage_max_steps
                v_max = self.lane0_voltage_max if self.lane0_voltage_max is not None else self.voltage_max_steps
            else:
                v_min = self.lane1_voltage_min if self.lane1_voltage_min is not None else -self.voltage_max_steps
                v_max = self.lane1_voltage_max if self.lane1_voltage_max is not None else self.voltage_max_steps
            for timing in range(-self.timing_max_steps, self.timing_max_steps + 1):
                for voltage in range(v_min, v_max + 1):
                    if lane == 0:
                        self.lane0_timing_list.append(timing)
                        self.lane0_voltage_list.append(voltage)
                        key = 't#{:d}#v#{:d}'.format(timing, voltage)
                        try:
                            error_count = self.lane0_data[key]
                            self.lane0_error_count_list.append(error_count)
                        except KeyError:
                            self.lane0_data[key] = INVALID_ERROR_COUNT
                            self.lane0_error_count_list.append(INVALID_ERROR_COUNT)
                    elif lane == 1:
                        self.lane1_timing_list.append(timing)
                        self.lane1_voltage_list.append(voltage)
                        key = 't#{:d}#v#{:d}'.format(timing, voltage)
                        try:
                            error_count = self.lane1_data[key]
                            self.lane1_error_count_list.append(error_count)
                        except KeyError:
                            self.lane1_data[key] = INVALID_ERROR_COUNT
                            self.lane1_error_count_list.append(INVALID_ERROR_COUNT)
                    else:
                        print('wrong lane_no')
                        return False

        #Lane-0 data tweaks
        self.lane0_timing_list_set = sorted(set(self.lane0_timing_list), key=int)
        self.lane0_voltage_list_set = sorted(set(self.lane0_voltage_list), key=int)
        self.lane0_x_len = len(self.lane0_timing_list_set)
        self.lane0_y_len = len(self.lane0_voltage_list_set)
        self.lane0_x_mid = len(self.lane0_timing_list_set) / 2
        self.lane0_y_mid = len(self.lane0_voltage_list_set) / 2

        for timing in self.lane0_timing_list:
            timing_adj = round((timing * self.timing_step), 4)
            self.lane0_timing_list_adj.append(timing_adj)

        for voltage in self.lane0_voltage_list:
            voltage_adj = round((voltage * self.voltage_step), 2)
            self.lane0_voltage_list_adj.append(voltage_adj)

        #Lane-1 data tweaks
        self.lane1_timing_list_set = sorted(set(self.lane1_timing_list), key=int)
        self.lane1_voltage_list_set = sorted(set(self.lane1_voltage_list), key=int)
        self.lane1_x_len = len(self.lane1_timing_list_set)
        self.lane1_y_len = len(self.lane1_voltage_list_set)
        self.lane1_x_mid = len(self.lane1_timing_list_set) / 2
        self.lane1_y_mid = len(self.lane1_voltage_list_set) / 2

        for timing in self.lane1_timing_list:
            timing_adj = round((timing * self.timing_step), 4)
            self.lane1_timing_list_adj.append(timing_adj)

        for voltage in self.lane1_voltage_list:
            voltage_adj = round((voltage * self.voltage_step), 2)
            self.lane1_voltage_list_adj.append(voltage_adj)

        for lane in self.lane_list:
            missing_data_count = self.validate_data(lane)
            if missing_data_count != 0:
                return False
            # Calculate eye center
            eye_width_result = self.calculate_eye_width_center(lane)
            if eye_width_result == False:
                return False
            lane_result = self.plot_eye(lane)
            # For PAM4 middle eye, do not include in pass/fail judgment
            if self.pam4_eye_type not in ('middle', 'all'):
                self.eom_pass.append(lane_result)

        # For PAM4 device side, always return PASS regardless of actual results
        if self.pam4_eye_type is not None and self.side != 'Host':
            return True

        return all(self.eom_pass)

    def validate_data(self, lane_no):
        missing_data_count = 0
        assert((lane_no == 0) or (lane_no == 1))
        if lane_no == 0:
            lane_data = self.lane0_data
            lane_timing_list = self.lane0_timing_list
            lane_voltage_list = self.lane0_voltage_list
            lane_error_count_list = self.lane0_error_count_list
            min_time = self.lane0_timing_list_set[0]
            max_time = self.lane0_timing_list_set[-1]
            min_volt = self.lane0_voltage_list_set[0]
            max_volt = self.lane0_voltage_list_set[-1]
        elif lane_no == 1:
            lane_data = self.lane1_data
            lane_timing_list = self.lane1_timing_list
            lane_voltage_list = self.lane1_voltage_list
            lane_error_count_list = self.lane1_error_count_list
            min_time = self.lane1_timing_list_set[0]
            max_time = self.lane1_timing_list_set[-1]
            min_volt = self.lane1_voltage_list_set[0]
            max_volt = self.lane1_voltage_list_set[-1]
        else:
            print('wrong lane_no')
            return False

        max_volt += 1
        for time in range(min_time, max_time):
            for volt in range(min_volt, max_volt):
                key = 't#{:d}#v#{:d}'.format(time, volt)
                try:
                    error_count = lane_data[key]
                except KeyError:
                    missing_data_count += 1
                    print('Log file is missing data. please check')
                    print('Lane={:d} Timing={:d} Voltage={:d}'.format(lane_no, time, volt))
        return missing_data_count

    def find_eye_width_boundary(self, lane_data, direction):
        boundary = None

        if direction == 'right':
            timing_range = range(0, self.timing_max_steps + 1)
            boundary_max = self.timing_max_steps
        elif direction == 'left':
            timing_range = range(0, -self.timing_max_steps - 1, -1)
            boundary_max = -self.timing_max_steps

        for timing in timing_range:
            key = 't#{:d}#v#{:d}'.format(timing, 0)
            error_count = lane_data[key]
            if error_count == INVALID_ERROR_COUNT:
                break
            elif error_count > 0:
                if direction == 'right':
                    boundary = timing - 1 if timing > 0 else timing
                else:
                    boundary = timing + 1 if timing < 0 else timing
                break
        else:
            boundary = boundary_max

        return boundary

    def calculate_eye_width_center(self, lane_no):
        assert((lane_no == 0) or (lane_no == 1))
        if lane_no == 0:
            lane_data = self.lane0_data
        elif lane_no == 1:
            lane_data = self.lane1_data
        else:
            print('wrong lane_no in calculate_eye_center')
            return False

        # For PAM4 'all' eye, no mask is needed - skip eye center calculation
        if self.pam4_eye_type == 'all':
            if lane_no == 0:
                self.lane0_eye_center = None
            else:
                self.lane1_eye_center = None
            return

        # For host side: if unipro version >= 3, fix timing center at 0 for both NRZ and PAM4 (non 'all' eye)
        if self.side == 'Host' and float(self.unipro_version) >= 3.0:
            if lane_no == 0:
                self.lane0_eye_center = 0
            else:
                self.lane1_eye_center = 0
            return

        # Find right and left eye boundaries using the helper function
        right_eye_width_boundary = self.find_eye_width_boundary(lane_data, 'right')
        left_eye_width_boundary = self.find_eye_width_boundary(lane_data, 'left')

        # Calculate eye center if both boundaries are found
        if right_eye_width_boundary is not None and left_eye_width_boundary is not None:
            eye_width = right_eye_width_boundary - left_eye_width_boundary + 1
            eye_center = left_eye_width_boundary + int(eye_width / 2)
            if lane_no == 0:
                self.lane0_eye_center = eye_center
            else:
                self.lane1_eye_center = eye_center

            print(f'Lane {lane_no}: Eye width boundaries found - Left: {left_eye_width_boundary}, Right: {right_eye_width_boundary}')
            print(f'Lane {lane_no}: Eye width: {eye_width}, Eye center: {eye_center}')
        else:
            print(f'Lane {lane_no}: Could not find eye width boundaries')
            if lane_no == 0:
                self.lane0_eye_center = None
            else:
                self.lane1_eye_center = None

    def in_eye_mask(self, x, y, lane_no):
        """
        Check if any part of the cell at (x, y) overlaps with the eye mask diamond.
        x and y are the cell center coordinates (UI and mV).
        Each cell spans [x-timing_step/2, x+timing_step/2] x [y-voltage_step/2, y+voltage_step/2].
        We find the nearest point of the cell to the diamond center and check if it is inside the mask.
        """
        assert((lane_no == 0) or (lane_no == 1))
        eye_center_timing_adj = None
        eye_center_step = self.lane0_eye_center if lane_no == 0 else self.lane1_eye_center
        if eye_center_step is not None:
            eye_center_timing_adj = round((eye_center_step * self.timing_step), 4)
            half_t = self.timing_step / 2.0
            half_v = self.voltage_step / 2.0
            # Nearest point of the cell to the diamond center (eye_center_timing_adj, 0)
            nearest_x = max(x - half_t, min(x + half_t, eye_center_timing_adj))
            nearest_y = max(y - half_v, min(y + half_v, 0.0))
            use_univ_v3_thresholds = (float(self.unipro_version) >= 3.0)
            if use_univ_v3_thresholds:
                if self.gear == 6:
                    return (abs(nearest_x - eye_center_timing_adj)/(T_EYE_HS_G6_RX_V6/2) + abs(nearest_y)/V_DIF_AC_HS_G6_RX_V6) <= 1
                elif self.gear == 5:
                    return (abs(nearest_x - eye_center_timing_adj)/(T_EYE_HS_G5_RX_V6/2) + abs(nearest_y)/V_DIF_AC_HS_G5_RX_V6) <= 1
                else:
                    return (abs(nearest_x - eye_center_timing_adj)/(T_EYE_HS_G4_RX_V6/2) + abs(nearest_y)/V_DIF_AC_HS_G4_RX_V6) <= 1
            else:
                if self.gear == 5:
                    return (abs(nearest_x - eye_center_timing_adj)/(T_EYE_HS_G5_RX/2) + abs(nearest_y)/V_DIF_AC_HS_G5_RX) <= 1
                else:
                    return (abs(nearest_x - eye_center_timing_adj)/(T_EYE_HS_G4_RX/2) + abs(nearest_y)/V_DIF_AC_HS_G4_RX) <= 1

    def plot_eye(self, lane_no):
        self.single_lane_eom_pass = True
        assert((lane_no == 0) or (lane_no == 1))
        if lane_no == 0:
            lane_title = 'Lane 0'
            lane_timing_list_adj = self.lane0_timing_list_adj
            lane_voltage_list_adj = self.lane0_voltage_list_adj
            lane_error_count_list = self.lane0_error_count_list
            x_mid = self.lane0_x_mid
            y_mid = self.lane0_y_mid
            lane_timing_list_set = self.lane0_timing_list_set
            lane_voltage_list_set = self.lane0_voltage_list_set
        elif lane_no == 1:
            lane_title = 'Lane 1'
            lane_timing_list_adj = self.lane1_timing_list_adj
            lane_voltage_list_adj = self.lane1_voltage_list_adj
            lane_error_count_list = self.lane1_error_count_list
            x_mid = self.lane1_x_mid
            y_mid = self.lane1_y_mid
            lane_timing_list_set = self.lane1_timing_list_set
            lane_voltage_list_set = self.lane1_voltage_list_set
        else:
            print('wrong lane_no')
            return False

        # Determine PAM4 flags for this plot
        is_pam4 = (self.pam4_eye_type is not None)
        is_pam4_all = (self.pam4_eye_type == 'all')
        is_pam4_middle = (self.pam4_eye_type == 'middle')
        is_pam4_device = (is_pam4 and self.side != 'Host')
        # Show PASS/FAIL text only for host upper/lower eyes (and NRZ)
        show_pass_fail = not is_pam4_middle and not is_pam4_device and not is_pam4_all
        # Perform PASS/FAIL judgment for all except middle eye and 'all' eye
        do_judgment = not is_pam4_middle and not is_pam4_all

        use_univ_v3_thresholds = (float(self.unipro_version) >= 3.0)
        if use_univ_v3_thresholds:
            if self.gear == 6:
                eye_width = T_EYE_HS_G6_RX_V6/2/self.timing_step
                eye_height = V_DIF_AC_HS_G6_RX_V6/self.voltage_step
            elif self.gear == 5:
                eye_width = T_EYE_HS_G5_RX_V6/2/self.timing_step
                eye_height = V_DIF_AC_HS_G5_RX_V6/self.voltage_step
            else:
                eye_width = T_EYE_HS_G4_RX_V6/2/self.timing_step
                eye_height = V_DIF_AC_HS_G4_RX_V6/self.voltage_step
        else:
            if self.gear == 5:
                eye_width = T_EYE_HS_G5_RX/2/self.timing_step
                eye_height = V_DIF_AC_HS_G5_RX/self.voltage_step
            else:
                eye_width = T_EYE_HS_G4_RX/2/self.timing_step
                eye_height = V_DIF_AC_HS_G4_RX/self.voltage_step

        fig, ax1 = plt.subplots(sharex=True, sharey=True)

        df0 = pd.DataFrame(list(zip(lane_timing_list_adj, lane_voltage_list_adj, lane_error_count_list)), columns=['UI', 'mV', 'count'])
        df1 = df0.pivot(index='mV', columns='UI', values='count')
        colors = ['#008000', '#FF0000', '#EE4040', '#DD2C2C', '#CD2626', '#8B3A3A', '#600000', '#000000', '#777777']
        boundaries = [0, 1, 10, 20, 30, 40, 50, 60, 64, 999]
        cmap = mcolors.LinearSegmentedColormap.from_list('custom_cmap', colors, N=256)
        norm = mcolors.BoundaryNorm(boundaries=boundaries, ncolors=256)
        ax2 = sns.heatmap(df1, annot=False, cmap=cmap, ax=ax1, norm=norm)

        if self.ufs_device_mfr_name != '':
            title_1 = self.side + ' ' + lane_title + ' : ' + self.ufs_device_mfr_name + ', ' + self.ufs_device_mfr_id + ' ' + self.ufs_device_size + ' ' + self.ufs_version_no + ' ' + self.ufs_gear
        else:
            title_1 = self.side + ' ' + lane_title + ' : < UFS Device information missing in the log > '

        # Append PAM4 eye type to title if applicable
        if self.pam4_eye_type is not None:
            title_1 += ' PAM4-' + self.pam4_eye_type

        if self.timing_step != 0:
            title_2 = 'X-axis  : Timing : max_steps={:d}, max_offset={:d}, step_size={:f}, value_range=[{:d} to {:d}, {:d}]'.format(
            self.timing_max_steps, self.timing_max_offset, self.timing_step, lane_timing_list_set[0], lane_timing_list_set[-1],
            len(lane_timing_list_set))
        else:
            title_2 = 'X-axis  : Timing : Timing Information is missing in the log'

        if self.voltage_step != 0:
            title_3 = 'Y-axis  : Voltage: max_steps={:d}, max_offset={:d}, step_size={:f}, value_range=[{:d} to {:d}, {:d}]'.format(
            self.voltage_max_steps, self.voltage_max_offset, self.voltage_step, lane_voltage_list_set[0], lane_voltage_list_set[-1],
            len(lane_voltage_list_set))
        else:
            title_3 = 'Y-axis  : Voltage: Voltage Information is missing in the log'

        eye_center_step = None
        eye_center_step = self.lane0_eye_center if lane_no == 0 else self.lane1_eye_center

        # Perform PASS/FAIL judgment (skipped for middle eye)
        if do_judgment:
            for (x, y, e) in zip(lane_timing_list_adj, lane_voltage_list_adj, lane_error_count_list):
                if eye_center_step is not None:
                    in_mask = self.in_eye_mask(x, y, lane_no)
                    if in_mask:
                        if e > 0:
                            self.single_lane_eom_pass = False
                        if e == INVALID_ERROR_COUNT:
                            self.single_lane_eom_skip_result = True
                else:
                    self.single_lane_eom_pass = False

        title_suffix = ''
        if self.eqtr_info:
            title_suffix += '\n' + self.eqtr_info
        if self.vcenter_info:
            title_suffix += '\n' + self.vcenter_info
        title = title_1 + '\n' + title_2 + '\n' + title_3 + title_suffix
        ax2.set_title(title, fontsize=17, fontweight='bold', loc='center')
        ax2.set_xlabel('UI', fontsize=14, fontweight='bold')
        ax2.set_ylabel('mV', fontsize=14, fontweight='bold')
        ax2.xaxis.label.set_color('blue')
        ax2.invert_yaxis()
        ax2.yaxis.label.set_color('green')

        # Only draw mask if eye center was found
        if eye_center_step is not None:
            x_mid = x_mid + eye_center_step
            # Find the Y coordinate corresponding to voltage=0 (the eye center).
            # in_eye_mask() uses 0.0 mV as the voltage center, so the drawn mask
            # must also be centered at voltage=0 in the data (not at y_mid which
            # is the index midpoint and may not coincide with voltage=0 when the
            # voltage range is asymmetric, e.g. -54 to 30 for an upper eye).
            if 0 in lane_voltage_list_set:
                y_center = lane_voltage_list_set.index(0) + 0.5
            else:
                y_center = y_mid  # fallback when voltage=0 is not in the data
            poly1_coords = [
                (x_mid - eye_width, y_center),
                (x_mid, y_center + eye_height),
                (x_mid + eye_width, y_center),
                (x_mid, y_center - eye_height),
            ]

            poly1 = patches.Polygon(poly1_coords, closed=True, facecolor='none', edgecolor='yellow', linewidth=2)
            ax2.add_patch(poly1)

            # Show PASS/FAIL text only for host upper/lower eyes (and NRZ)
            if show_pass_fail and self.single_lane_eom_skip_result == False:
                if self.single_lane_eom_pass == True:
                    plt.text(x_mid, y_center, 'PASS', fontsize=12, ha='center', va='center', color='blue')
                else:
                    plt.text(x_mid, y_center, 'FAIL', fontsize=12, ha='center', va='center', color='yellow')

        eom_basename = os.path.splitext(os.path.basename(self.file_name))[0]
        lane_basename = eom_basename.replace('lane_0_1', 'lane_{}'.format(lane_no))
        plt.savefig('{}_eye.png'.format(lane_basename), bbox_inches='tight', dpi=120)

        return self.single_lane_eom_pass

def print_usage():
    print('-' * 60)
    print('{:s} <your_eom_report.eom>'.format(sys.argv[0]))
    print('-' * 60)

if __name__ == '__main__':
    if len(sys.argv) != 2:
        print_usage()
        quit()
    plot_inst = ufs_eye_monitor_plot()
    plot_inst.open_file(sys.argv[1])
