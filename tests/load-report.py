"""Summarize one or more runs of tests/load-profile.ps1 (Python 3.9+, no packages)."""
import argparse
from collections import Counter, defaultdict
import csv
from math import ceil
from pathlib import Path


def read(path):
    with path.open(encoding='utf-8-sig', newline='') as f:
        return [{k: v if k in ('event', 'stage') else int(v) for k, v in row.items()}
                for row in csv.DictReader(f)]


def covered(intervals):
    """Time with at least one active interval. Count overlaps once."""
    total = end = 0
    for start, stop in sorted(intervals):
        total += max(0, stop - max(start, end))
        end = max(end, stop)
    return total


def load_breakdown(rows, start, stop, complete=True):
    """Partition wall time. Concurrent work cannot be assigned to one cause."""
    if stop <= start:
        return
    categories = {'parse_page': 'HTML conversion', 'discover_imports': 'module discovery',
                  'script_slice': 'startup scripts', 'script_response': 'fetch callbacks',
                  'decode_image': 'image decoding', 'render': 'rendering', 'layout': 'rendering',
                  'paint': 'painting', 'window_paint': 'painting'}
    edges = []
    for r in rows:
        event = r['event']
        name = 'network requests' if event.startswith('fetch_') else categories.get(event)
        a, b = max(start, r['us'] - r['durationUs']), min(stop, r['us'])
        if name and a < b:
            edges.extend([(a, name, 1), (b, name, -1)])
    previous = start
    active, times = Counter(), Counter()
    for at, name, change in sorted(edges):
        if at > previous:
            group = 'concurrent stages' if len(active) > 1 else next(iter(active), 'other')
            times[group] += at - previous
        active[name] += change
        if not active[name]:
            del active[name]
        previous = at
    if previous < stop:
        times['other'] += stop - previous
    label = 'Initial load' if complete else 'Observed load window'
    print(f'{label} by wall time, counting each interval once')
    for group, duration in times.most_common():
        print(f'  {group:<20} {duration/1000:8.2f} ms  {duration/(stop-start):6.1%}')


def requests(rows, start, stop):
    """Intersect request lifetimes with this window. Charge bytes at completion."""
    spans = defaultdict(list)
    sizes = Counter()
    for r in rows:
        if not r['event'].startswith('fetch_'):
            continue
        a, b = max(start, r['us'] - r['durationUs']), min(stop, r['us'])
        if a >= b:
            continue
        key = r['event'][6:]
        spans[key].append((a, b))
        if r['us'] <= stop:
            sizes[key] += r['bytes']
    if not spans:
        return
    intervals = [interval for group in spans.values() for interval in group]
    print(f'Fetch wall time {covered(intervals)/1000:.1f} ms over {len(intervals)} requests')
    print('  Overlap within each group is counted once. Body bytes count on completion.')
    for key, group in sorted(spans.items(), key=lambda item: covered(item[1]), reverse=True):
        size = f'{sizes[key]:,} bytes' if sizes[key] else 'no bytes recorded'
        print(f'  {key:<14} {len(group):4} requests {covered(group)/1000:8.2f} ms   {size}')
    for key, label in [('http_headers', 'Send through response headers'), ('http_body', 'Read bodies')]:
        phase = [(max(start, r['us'] - r['durationUs']), min(stop, r['us'])) for r in rows
                 if r['event'] == key and r['us'] > start and r['us'] - r['durationUs'] < stop]
        if phase:
            print(f'  {label:<30} {covered(phase)/1000:8.2f} ms within requests')


def distribution(name, times):
    if not times:
        return
    ordered = sorted(times)
    def percentile(q):
        return ordered[ceil(len(ordered) * q) - 1] / 1000
    print(f'{name:<25} n={len(ordered):4}   median {percentile(.5):7.2f} ms   '
          f'p95 {percentile(.95):7.2f} ms   max {percentile(1):7.2f} ms')


def response_limits(rows):
    """Match size refusals to the enclosing fetch on the same worker."""
    pending = {}
    counts = Counter()
    for row in rows:
        thread = row['thread']
        if row['event'] == 'response_limit':
            if thread in pending:
                counts['unknown', pending[thread]['bytes']] += 1
            pending[thread] = row
        elif row['event'].startswith('fetch_') and thread in pending:
            limit = pending.pop(thread)
            # Video downloads and truncated traces can lack a fetch span.
            # A later job on the same worker must not inherit the refusal.
            start = row['us'] - row['durationUs']
            kind = row['event'][6:] if start <= limit['us'] <= row['us'] else 'unknown'
            counts[kind, limit['bytes']] += 1
    for limit in pending.values():
        counts['unknown', limit['bytes']] += 1
    return counts


def memory_peaks(rows, samples, start, stop):
    """Identify when Windows first reported each high-water mark, even after a free."""
    initial = [r for r in rows if start <= r['us'] <= stop]
    for field, label in [('peakWorkingSet', 'resident'), ('peakCommit', 'committed')]:
        before = max(r[field] for r in initial)
        peak = max(r[field] for r in rows + samples)
        observed = next((r for r in rows if r[field] == peak), None)
        if observed:
            when = 'during' if observed['us'] <= stop else 'after'
            time = (observed['us'] - start) / 1000
            detail = f"first recorded {when} load at {observed['event']} (+{time:.1f} ms)"
        else:
            stage = next(r['stage'] for r in samples if r[field] == peak)
            detail = f'only observed by the external sampler at {stage}'
        print(f'Peak {label} memory {before:,} bytes through initial load, {peak:,} bytes overall')
        print(f'  Overall peak {detail}')


def process_memory_peaks(rows, samples):
    """Windows high-water marks belong to the process, not a navigation."""
    for field, label in [('peakWorkingSet', 'resident'), ('peakCommit', 'committed')]:
        peak = max(r[field] for r in rows + samples)
        observed = next((r for r in rows if r[field] == peak), None)
        if observed:
            detail = f"first recorded at {observed['event']} (trace +{observed['us']/1000:.1f} ms)"
        else:
            stage = next(r['stage'] for r in samples if r[field] == peak)
            detail = f'only observed by the external sampler at {stage}'
        print(f'Process-wide peak {label} memory {peak:,} bytes; {detail}')
    print('  Windows high-water marks span all navigations in this process.')


def report_navigation(rows, samples, start, stop, end, complete=True, single=True):
    """Summarize one navigation window, with no milestones from a later one."""
    events = defaultdict(list)
    for row in rows:
        events[row['event']].append(row)
    if complete:
        print(f'Navigation to initial load completion {(stop-start)/1000:.1f} ms')
    print('Milestone                    elapsed      step       resident    private     resident change')
    previous = events['navigate'][0]
    for key in ['navigate','resources_ready','scripts_begin','scripts_done','load_complete']:
        if not events[key]:
            continue
        current = events[key][0]
        print(f"{key:<26} {(current['us']-start)/1000:7.1f} ms {(current['us']-previous['us'])/1000:7.1f} ms"
              f" {current['workingSet']/1e6:8.2f} MB {current['privateBytes']/1e6:7.2f} MB"
              f" {(current['workingSet']-previous['workingSet'])/1e6:+8.2f} MB")
        previous = current
    if single and complete:
        memory_peaks(rows, samples, start, stop)
    else:
        initial = [r for r in rows if start <= r['us'] <= stop]
        label = 'initial load' if complete else 'observed load window'
        print(f"Largest recorded resident memory {max(r['workingSet'] for r in initial):,} bytes"
              f" and private memory {max(r['privateBytes'] for r in initial):,} bytes during {label}")
    if events['js_heap']:
        print(f"Largest sampled JS heap {max(r['bytes'] for r in events['js_heap']):,} bytes")
    load_breakdown(rows, start, stop, complete)
    print('During initial load' if complete else 'During observed load window')
    requests(rows, start, stop)
    ending = 'load completion' if complete else 'the load window ended'
    print(f'Inclusive times can overlap. Native stages below cover the last render before {ending}.')
    for key in ['parse_page','discover_imports','decode_image','script_slice','render','layout','paint']:
        durations = [min(r['durationUs'], r['us'] - start) for r in events[key]
                     if start <= r['us'] <= stop]
        if durations:
            print(f'{key:<25} {sum(durations)/1000:8.2f} ms in {len(durations)} calls')
    stages = ['parse_start','gumbo_ready','dom_ready','parser_released','cascade_ready','styles_ready','boxes_ready','render']
    renders = [r for r in events['parse_start'] if r['us'] <= stop]
    if renders:
        previous = renders[-1]
        for key in stages[1:]:
            current = next((r for r in events[key] if previous['us'] <= r['us'] <= stop and
                            r['thread'] == previous['thread']), None)
            if current is None:
                continue
            print(f"  {key:<23} {(current['us']-previous['us'])/1000:8.2f} ms"
                  f" {(current['workingSet']-previous['workingSet'])/1e6:+8.2f} MB resident"
                  f" {(current['privateBytes']-previous['privateBytes'])/1e6:+8.2f} MB private")
            previous = current
    if complete:
        print('After initial load')
        requests(rows, stop, end)
        for key in ['script_response', 'decode_image', 'render']:
            durations = [r['durationUs'] for r in events[key] if r['us'] > stop]
            if durations:
                print(f'{key:<25} {sum(durations)/1000:8.2f} ms in {len(durations)} calls')
    scope = 'the run' if single else 'this navigation window'
    decoded = sum(r['bytes'] for r in events['decode_image'])
    if decoded:
        print(f'Decoded image pixels across {scope} {decoded:,} bytes')
    if events['pending_limit']:
        refused = sum(r['bytes'] for r in events['pending_limit'])
        print(f'Fetch calls refused at pending limit, including retries {refused:,}')
    if events['http_body']:
        received = sum(r['bytes'] for r in events['http_body'])
        print(f'HTTP body bytes read across {scope}, including partial reads {received:,}')
    for key in ['request_invalid', 'request_blocked', 'request_failed', 'http_error', 'script_interrupted']:
        if events[key]:
            print(f'{key:<25} {len(events[key]):4} across {scope}')
    for key, label in [('response_limit', 'Per-response limit'), ('transfer_exhausted', 'Page download limit')]:
        if events[key]:
            discarded = sum(r['bytes'] for r in events[key])
            print(f'{label:<25} {len(events[key]):4} refusals, {discarded:,} body bytes discarded')
    for (kind, cap), count in sorted(response_limits(rows).items()):
        print(f'  {kind:<23} {count:4} over the {cap:,}-byte response limit')
    if not complete:
        return
    # A native paint message can now update several disjoint rectangles. Use
    # completion of the whole message for latency, including its last blit.
    paints = [r for r in (events['window_paint'] or events['paint']) if r['us'] > stop]
    wheels = events['wheel']
    first_input = min((r['us']-r['durationUs'] for r in wheels), default=end)
    print(f"Paints after load before first wheel or trace end {sum(r['us'] < first_input for r in paints)}"
          f" in {max(0,first_input-stop)/1e6:.2f} s (includes captures)")
    distribution('Paint after load', [r['durationUs'] for r in paints])
    distribution('Wheel handler', [r['durationUs'] for r in wheels])
    distribution('Nested wheel hit test', [r['durationUs'] for r in events['wheel_hit_test']])
    # Multiple wheel messages may be coalesced into one paint. This is a proxy
    # for first possible feedback, not a monitor presentation timestamp.
    latency = []
    index = 0
    for w in wheels:
        while index < len(paints) and paints[index]['us'] < w['us']:
            index += 1
        if index < len(paints):
            latency.append(paints[index]['us'] - w['us'] + w['durationUs'])
    distribution('Wheel to next paint', latency)
    causes = Counter(r['event'] for r in rows if r['us'] > stop and (r['event'].endswith('_invalidate') or
                     r['event'] in ('script_repaint','script_scroll','scroll_full','scroll_copy')))
    if causes:
        print('After load   ' + ', '.join(f'{k} {n}' for k, n in causes.most_common()))
    travel = [str(r['scroll']) for r in samples if r['stage'] == 'wheel-15']
    if travel:
        print('Small wheel positions   ' + ', '.join(travel))


def report(directory):
    rows = read(directory / 'trace.csv')
    samples = read(directory / 'samples.csv') if (directory / 'samples.csv').is_file() else []
    starts = [index for index, row in enumerate(rows) if row['event'] == 'navigate']
    if not starts:
        raise ValueError(f'{directory} has no navigation')
    single = len(starts) == 1
    print(f'\n{directory}')
    if not single:
        print(f'{len(starts)} navigation windows; each ends at the next navigation or trace end.')
        print('  Timed spans are clipped to each window; trace events do not identify request ownership.')
        process_memory_peaks(rows, samples)
    for number, index in enumerate(starts, 1):
        following = starts[number] if number < len(starts) else len(rows)
        window = rows[index:following]
        start = window[0]['us']
        end = rows[following]['us'] if following < len(rows) else max(r['us'] for r in window)
        completions = [r for r in window if r['event'] == 'load_complete']
        if len(completions) > 1:
            raise ValueError(f'{directory} navigation {number} has multiple load completions')
        complete = bool(completions)
        stop = completions[0]['us'] if complete else end
        if not single:
            print(f'\nNavigation {number} (trace +{start/1000:.1f} ms)')
        if not complete:
            ending = 'next navigation' if following < len(rows) else 'trace end'
            print(f'Navigation incomplete at {ending} after {(end-start)/1000:.1f} ms')
        if single and not complete:
            process_memory_peaks(rows, samples)
        # Sampler timestamps use a different origin from trace timestamps. Keep
        # their high-water marks process-wide instead of assigning them to a page.
        report_navigation(window, samples if single else [], start, stop, end, complete, single)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', type=Path, nargs='+', help='Run directory containing trace.csv and optionally samples.csv')
    for run in parser.parse_args().runs:
        report(run)
