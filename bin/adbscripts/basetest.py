import sys

class BaseResult1(object):
    ''' Every result must have the following values in a dictionary '''
    data = {}
    data['id'] = '00000000-0000-0000-0000-000000000000'
    data['version'] = '0.0'
    data['description'] = 'Base result, empty'
    data['units'] = ''
    data['test_ran'] = 0
    data['min'] = 0
    data['max'] = sys.maxsize
    data['value'] = 0
    data['stdev'] = 0
    data['num_samples'] = 0
    data['status'] = 'FAIL'

    def __init__(self):
        self.data['test_ran'] = 0


class BaseResult(object):
    ''' Every result must have the following values in a dictionary '''
    id_str = '0'
    result_id = '0.1'
    version = '0.0'
    description = 'Base result, empty'
    units = ''
    minimum = 0
    maximum = sys.maxsize
    value = 0
    stdev = 0
    num_samples = 0
    duration_sec = 0
    test_ran = 'no'
    status = 'FAIL'
    def __init__(self):
        self.test_ran = 0

    def __str__(self):
        line = "{0},{1},{2},{3},{4},{5},{6},{7},{8},{9},{10},{11},{12}\n".format(
            self.id_str,
            self.result_id,
            self.version,
            self.description,
            self.units,
            self.minimum,
            self.maximum,
            self.value,
            self.stdev,
            self.num_samples,
            self.test_ran,
            self.duration_sec,
            self.status)
        return line

class BaseTest(object):
    ''' Base test case for all other tests '''
    results = []

    def __init__(self):
        results.append(BaseResult())
        return

    def run(self):
        for r in results:
            r.test_ran = 'yes'

        return

    def get_results(self):
        return self.results

    def __str__(self):
        data = ""
        for r in self.results:
            data = data + str(r)
        return data



