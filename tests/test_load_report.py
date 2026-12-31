"""Run with python tests/test_load_report.py."""
from pathlib import Path
import runpy
import unittest

response_limits = runpy.run_path(str(Path(__file__).with_name('load-report.py')))['response_limits']


def event(thread, us, name, duration=0, size=0):
    return dict(thread=thread, us=us, event=name, durationUs=duration, bytes=size)


class ResponseLimits(unittest.TestCase):
    def test_concurrent_transfers(self):
        rows = [event(1, 10, 'response_limit', size=512),
                event(2, 11, 'response_limit', size=512),
                event(2, 12, 'http_body', 5, 512),
                event(2, 13, 'fetch_style', 8),
                event(1, 14, 'fetch_script', 6),
                event(1, 20, 'response_limit', size=512),
                event(1, 21, 'fetch_script', 3)]
        self.assertEqual(response_limits(rows), {('script', 512): 2, ('style', 512): 1})

    def test_missing_spans_and_worker_reuse(self):
        rows = [event(1, 10, 'response_limit', size=100),
                event(1, 30, 'fetch_script', 5),
                event(2, 40, 'response_limit', size=200),
                event(2, 50, 'response_limit', size=300),
                event(2, 51, 'fetch_frame', 5),
                event(1, 60, 'response_limit', size=100)]
        self.assertEqual(response_limits(rows), {('unknown', 100): 2, ('unknown', 200): 1,
                                                 ('frame', 300): 1})


if __name__ == '__main__':
    unittest.main()
