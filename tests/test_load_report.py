"""Run with python tests/test_load_report.py."""
from contextlib import redirect_stdout
import csv
import io
from pathlib import Path
import runpy
from tempfile import TemporaryDirectory
import unittest

load_report = runpy.run_path(str(Path(__file__).with_name('load-report.py')))
response_limits = load_report['response_limits']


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


def trace_event(us, name, working=100, peak=900, duration=0):
    return dict(event(1, us, name, duration), workingSet=working, privateBytes=working // 2,
                peakWorkingSet=peak, peakCommit=peak // 2)


class NavigationReports(unittest.TestCase):
    def report(self, rows, samples=None):
        with TemporaryDirectory() as temporary:
            directory = Path(temporary)
            for name, records in [('trace', rows), ('samples', samples)]:
                if records is None:
                    continue
                with (directory / f'{name}.csv').open('w', newline='', encoding='utf-8') as output:
                    writer = csv.DictWriter(output, fieldnames=records[0].keys())
                    writer.writeheader()
                    writer.writerows(records)
            output = io.StringIO()
            with redirect_stdout(output):
                load_report['report'](directory)
            return output.getvalue()

    def test_single_completed_navigation_keeps_existing_summary(self):
        output = self.report([trace_event(1000, 'navigate'),
                              trace_event(6000, 'resources_ready', 200),
                              trace_event(11000, 'load_complete', 300)])
        self.assertIn('Navigation to initial load completion 10.0 ms', output)
        self.assertIn('Peak resident memory 900 bytes through initial load, 900 bytes overall', output)
        self.assertIn('After initial load', output)
        self.assertNotIn('Process-wide peak', output)
        self.assertNotIn('Navigation 1 (', output)

    def test_redirected_navigation_and_completed_navigation_are_separate(self):
        rows = [trace_event(1000, 'navigate'),
                trace_event(2000, 'parse_start'),
                trace_event(2500, 'gumbo_ready'),
                trace_event(3000, 'scripts_begin', 900),
                trace_event(3500, 'render', 800, duration=2000),
                trace_event(10000, 'navigate', 200),
                trace_event(12000, 'resources_ready', 300),
                # This span began before the second navigation. Its reported
                # time must be clipped to the second navigation's window.
                trace_event(12000, 'fetch_script', 300, duration=5000),
                trace_event(14000, 'scripts_done', 350),
                trace_event(14500, 'render', 400, duration=1000),
                trace_event(15000, 'load_complete', 400),
                trace_event(18000, 'window_paint', 250, duration=100)]
        samples = [dict(ms=30, stage='idle', workingSet=600, privateBytes=300,
                        peakWorkingSet=1200, peakCommit=600, scroll=0)]
        output = self.report(rows, samples)
        first, second = output.split('\nNavigation 1 (', 1)[1].split('\nNavigation 2 (', 1)
        self.assertIn('Navigation incomplete at next navigation after 9.0 ms', first)
        self.assertIn('scripts_begin', first)
        self.assertIn('gumbo_ready', first)
        self.assertNotIn('load_complete', first)
        self.assertNotIn('After initial load', first)
        self.assertIn('Navigation to initial load completion 5.0 ms', second)
        self.assertIn('resources_ready                2.0 ms', second)
        self.assertNotIn('scripts_begin', second)
        self.assertNotIn('gumbo_ready', second)
        self.assertIn('Fetch wall time 2.0 ms over 1 requests', second)
        self.assertIn('Largest recorded resident memory 400 bytes and private memory 200 bytes', second)
        self.assertEqual(output.count('Process-wide peak resident memory 1,200 bytes'), 1)
        self.assertIn('only observed by the external sampler at idle', output)
        self.assertNotIn('Peak resident memory', first + second)

    def test_incomplete_trace_has_no_completion_timing(self):
        output = self.report([trace_event(1000, 'navigate'),
                              trace_event(6000, 'resources_ready')])
        self.assertIn('Navigation incomplete at trace end after 5.0 ms', output)
        self.assertNotIn('Navigation to initial load completion', output)
        self.assertNotIn('After initial load', output)


if __name__ == '__main__':
    unittest.main()
