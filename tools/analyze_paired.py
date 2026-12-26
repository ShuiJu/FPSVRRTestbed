#!/usr/bin/env python3
"""VRR v1 offline analysis; human is the statistical unit, not session or trial."""

import argparse
import csv
import importlib
import json
import math
from collections import defaultdict
from pathlib import Path
import sys

REPLICATES = 10_000


def dependencies():
    modules, missing = {}, []
    for name in ('numpy', 'scipy'):
        try:
            modules[name] = importlib.import_module(name)
        except ImportError:
            missing.append(name)
    if missing:
        raise ImportError('Missing dependencies: ' + ', '.join(missing) + ' (install NumPy and SciPy)')
    return modules['numpy'], importlib.import_module('scipy.stats')


def na(reason, **fields):
    return {'status': 'NA', 'reason': reason, **fields}


def number(value):
    if value is None or str(value).strip().lower() in ('', 'na', 'null'):
        return None
    value = float(value)
    if not math.isfinite(value):
        raise ValueError('non-finite metric; use blank/null/NA for missing data')
    return value


def _read_input(path, participant):
    """Standard-library validation; labels never inferred from anonymous sessions."""
    primary_endpoint = None
    with Path(path).open(encoding='utf-8-sig', newline='') as source:
        if Path(path).suffix.lower() == '.json':
            doc = json.load(source)
            if (not isinstance(doc, dict) or doc.get('schema') != 'vrr.study.v1' or not doc.get('session')
                    or not isinstance(doc.get('practice'), bool) or not isinstance(doc.get('trials'), list)
                    or doc.get('scheduled') != len(doc['trials'])):
                raise ValueError('not a complete vrr.study.v1 report')
            primary_endpoint = doc.get('primary_endpoint')
            if not isinstance(primary_endpoint, str) or not primary_endpoint.strip():
                raise ValueError(f'{path}: study JSON requires primary_endpoint')
            rows = [dict(t, session=doc['session'], practice=doc['practice']) for t in doc['trials']]
        else:
            reader = csv.DictReader(source)
            fields = reader.fieldnames or []
            if not {'block', 'test', 'reference'} <= set(fields) or len(set(fields)) != len(fields):
                raise ValueError('CSV requires distinct block,test,reference columns')
            rows = list(reader)
    out = []
    for row in rows:
        if None in row or not isinstance(row, dict):
            raise ValueError('malformed report row')
        who = str(participant or row.get('participant') or '').strip()
        if not who:
            raise ValueError('participant required; use participant column or --participant for each export')
        kind = row.get('kind', 'comparison')
        if kind not in ('comparison', 'same_test', 'same_reference', 'no_target'):
            raise ValueError('unknown trial kind: ' + str(kind))
        practice = str(row.get('practice', 'false')).lower()
        if practice not in ('true', 'false', '1', '0'):
            raise ValueError('invalid practice flag')
        test, ref = number(row.get('test')), number(row.get('reference'))
        block = str(row.get('block') or '').strip()
        reason = row.get('missing_reason') or ('missing_pair' if test is None or ref is None else '')
        exclude = kind != 'comparison' or practice in ('true', '1')
        if not exclude and not block and not reason:
            raise ValueError('valid metric pair requires block')
        out.append((who, str(row.get('session') or ''), block, test, ref, str(reason) if reason else '', exclude,
                    str(row.get('trial') or '')))
    return out, primary_endpoint


def read_rows(path, participant=None):
    return _read_input(path, participant)[0]


def read_inputs(paths, participants):
    """Reject incompatible primary metrics before running any statistics."""
    rows = []
    expected_endpoint = None
    for path, participant in zip(paths, participants, strict=True):
        incoming, endpoint = _read_input(path, participant)
        if endpoint is not None:
            if expected_endpoint is not None and endpoint != expected_endpoint:
                raise ValueError(f'{path}: primary_endpoint {endpoint!r} does not match {expected_endpoint!r}')
            expected_endpoint = endpoint
        rows.extend(incoming)
    return rows


def collect(rows):
    people = defaultdict(lambda: defaultdict(list))
    missing = defaultdict(int)
    counts = defaultdict(lambda: [0, 0])
    seen, owner = set(), {}
    excluded = 0
    for who, session, block, test, ref, reason, exclude, trial in rows:
        if session and owner.setdefault(session, who) != who:
            raise ValueError('one session cannot represent multiple participants: ' + session)
        if trial:
            key = who, session, trial
            if key in seen:
                raise ValueError('duplicate trial in session: ' + repr(key))
            seen.add(key)
        if exclude:
            excluded += 1
            continue
        counts[who][1] += 1
        if reason:
            missing[reason] += 1
            continue
        people[who][session, block].append([test, ref])
        counts[who][0] += 1
    return people, dict(missing), dict(counts), excluded


def aggregate(np, array, endpoint, minimum=True):
    if endpoint == 'mean':
        return np.mean(array, axis=0)
    if endpoint == 'median':
        return np.median(array, axis=0)
    if minimum and len(array) < 20:
        return None
    return np.quantile(array, .95, axis=0)


def paired_t(np, stats, diff):
    n = len(diff)
    if n < 2:
        return na('fewer than two paired participants', t=None, p=None, mean_diff=None, d_z=None, ci95=None)
    mean, sd = float(np.mean(diff)), float(np.std(diff, ddof=1))
    if sd == 0:
        return na('all differences zero' if mean == 0 else 'zero variance', t=None, p=None, mean_diff=mean, d_z=None, ci95=None)
    se = sd / math.sqrt(n)
    t = mean / se
    half = float(stats.t.ppf(.975, n - 1)) * se
    return {'status': 'ok', 't': t, 'p': float(2 * stats.t.sf(abs(t), n - 1)), 'mean_diff': mean,
            'd_z': mean / sd, 'ci95': [mean - half, mean + half], 'df': n - 1}


def wilcoxon(np, stats, diff):
    median = float(np.median(diff)) if len(diff) else None
    nonzero = diff[diff != 0]
    n = len(nonzero)
    fields = {'n_nonzero': n, 'zeros_removed': len(diff) - n, 'ties': 'average ranks', 'median_diff': median}
    reason = ('all differences zero' if len(diff) and not n else 'fewer than two nonzero paired differences' if n < 2
              else 'zero variance' if np.all(nonzero == nonzero[0]) else None)
    if reason:
        return na(reason, statistic=None, p=None, r=None, **fields)
    ranks = stats.rankdata(abs(nonzero), method='average')
    positive = float(sum(ranks[nonzero > 0]))
    negative = float(sum(ranks)) - positive
    if n <= 25:
        # Exact two-sided sign permutation of observed (possibly tied) midranks.
        doubled = [int(2 * rank) for rank in ranks]
        paths = [1] + [0] * sum(doubled)
        visited = 0
        for rank in doubled:
            for i in range(visited, -1, -1):
                paths[i + rank] += paths[i]
            visited += rank
        p = sum(count for i, count in enumerate(paths) if min(i, visited-i) <= 2 * min(positive, negative)) / (2 ** n)
        method = 'exact sign permutation on midranks'
        r = (positive - negative) / (positive + negative)
        measure = 'paired rank-biserial'
    else:
        z = (positive - negative) / math.sqrt(float(np.dot(ranks, ranks)))
        p = float(2 * stats.norm.sf(abs(z)))
        method = 'normal approximation with tie-adjusted variance, no continuity correction'
        r = z / math.sqrt(n)
        measure = 'Z/sqrt(n_nonzero)'
    return {'status': 'ok', 'statistic': min(positive, negative), 'p': p, 'method': method,
            'r': r, 'r_definition': measure, **fields}


def exact_binomial(stats, successes, trials, p0=.5, independent=False):
    if trials < 0 or not 0 <= successes <= trials or not 0 < p0 < 1:
        raise ValueError('invalid binomial counts or baseline')
    fields = {'successes': successes, 'trials': trials, 'p0': p0, 'proportion': successes / trials if trials else None}
    if not independent or not trials:
        return na('independent Bernoulli responses not established' if not independent else 'no valid observations',
                  p=None, ci95=None, **fields)
    result = stats.binomtest(successes, trials, p0)
    ci = result.proportion_ci(confidence_level=.95, method='exact')
    return {'status': 'ok', 'p': float(result.pvalue), 'ci95': [float(ci.low), float(ci.high)],
            'method': 'two-sided exact; Clopper–Pearson', **fields}


def holm(values):
    """NA remains in the prespecified family size; never silently drop endpoints."""
    if any(p is not None and (not math.isfinite(p) or not 0 <= p <= 1) for p in values):
        raise ValueError('Holm p-values must be in [0,1] or NA')
    adjusted, largest = [None] * len(values), 0.
    for rank, (p, index) in enumerate(sorted((p, i) for i, p in enumerate(values) if p is not None)):
        largest = max(largest, min(1., (len(values)-rank)*p))
        adjusted[index] = largest
    return adjusted


def hierarchical_bootstrap(np, people, endpoint, seed):
    fields = {'replicates': REPLICATES, 'seed': seed, 'levels': ['participant', 'paired_block']}
    n = len(people)
    if n < 2:
        return na('fewer than two paired participants; blocks descriptive only', mean_diff_ci95=None, d_z_ci95=None, **fields)
    paired = np.concatenate([block for person in people for block in person])
    if np.all(paired[:, 0] == paired[:, 1]):
        return na('all differences zero', mean_diff_ci95=None, d_z_ci95=None, **fields)
    if endpoint == 'mean' and np.ptp(paired[:, 0]-paired[:, 1]) == 0:
        return na('zero variance', mean_diff_ci95=None, d_z_ci95=None, **fields)
    rng = np.random.default_rng(seed)
    means, effects = [], []
    for _ in range(REPLICATES):
        differences = []
        for i in rng.integers(n, size=n):
            blocks = people[i]
            sample = np.concatenate([blocks[b] for b in rng.integers(len(blocks), size=len(blocks))])
            metric = aggregate(np, sample, endpoint)
            if metric is None:
                break
            differences.append(float(metric[0] - metric[1]))
        if len(differences) != n:
            continue
        mean = float(np.mean(differences))
        means.append(mean)
        sd = float(np.std(differences, ddof=1))
        if sd > 0 and math.isfinite(sd):
            effects.append(mean / sd)
    interval = lambda xs: [float(x) for x in np.quantile(xs, [.025, .975])]
    if len(means) != REPLICATES:
        return na('some resamples below the P95 event floor', valid_replicates=len(means),
                  mean_diff_ci95=None, d_z_ci95=None, **fields)
    # Do not silently condition the effect CI on non-degenerate draws.
    effect_reason = None if len(effects) == REPLICATES else 'zero variance in one or more bootstrap draws'
    return {'status': 'ok', **fields, 'mean_diff_ci95': interval(means),
            'd_z_ci95': interval(effects) if effect_reason is None else None,
            'd_z_na_reason': effect_reason, 'effect_valid_replicates': len(effects)}


def analyze(np, stats, rows, endpoint, method, seed):
    people, missing, counts, excluded = collect(rows)
    records, boot, diffs = [], [], []
    for who, (valid, total) in sorted(counts.items()):
        blocks = [np.asarray(v, dtype=float) for _, v in sorted(people[who].items())]
        metric = aggregate(np, np.concatenate(blocks), endpoint) if blocks else None
        row = {'participant': who, 'valid_pairs': valid, 'scheduled': total, 'blocks': len(blocks)}
        if metric is None:
            row.update(na('P95 needs at least 20 paired events' if valid else 'no valid pairs', test=None, reference=None, diff=None))
        else:
            test, ref = map(float, metric)
            row.update(test=test, reference=ref, diff=test-ref,
                       status='exploratory' if endpoint == 'p95' and valid < 100 else 'ok')
            diffs.append(test - ref)
            boot.append(blocks)
        records.append(row)
    diff = np.asarray(diffs)
    output = {'unit': 'participant', 'direction': 'test - reference', 'alternative': 'two-sided', 'endpoint': endpoint,
              'n': len(diffs), 'participants': records, 'missing': missing, 'excluded_controls_or_practice': excluded}
    output['paired_t'] = paired_t(np, stats, diff) if method == 't' else na('not prespecified')
    output['wilcoxon'] = wilcoxon(np, stats, diff) if method == 'wilcoxon' else na('not prespecified')
    output['bootstrap'] = hierarchical_bootstrap(np, boot, endpoint, seed)
    return output


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inputs', type=Path, nargs='*')
    parser.add_argument('--participant', action='append', help='one explicit participant ID per input file, in order')
    parser.add_argument('--endpoint', choices=('mean', 'median', 'p95'), default='mean')
    parser.add_argument('--method', choices=('t', 'wilcoxon', 'descriptive'), default='descriptive')
    parser.add_argument('--seed', type=int, default=6701)
    parser.add_argument('--binomial', type=int, nargs=2, metavar=('SUCCESSES', 'TRIALS'))
    parser.add_argument('--independent-bernoulli', action='store_true', help='assert independent responses; not inferred from study reports')
    parser.add_argument('--holm', type=number, nargs='+', metavar='P', help='prespecified secondary family including NA')
    parser.add_argument('-o', '--output', type=Path)
    args = parser.parse_args(argv)
    try:
        np, stats = dependencies()
        if not (args.inputs or args.binomial or args.holm):
            raise ValueError('supply inputs, --binomial, or --holm')
        if args.participant and len(args.participant) != len(args.inputs):
            raise ValueError('provide exactly one --participant per input')
        result = {'schema': 'vrr.analysis.v1'}
        if args.inputs:
            who = args.participant or [None] * len(args.inputs)
            rows = read_inputs(args.inputs, who)
            result.update(analyze(np, stats, rows, args.endpoint, args.method, args.seed))
        if args.binomial:
            result['binomial'] = exact_binomial(stats, *args.binomial, independent=args.independent_bernoulli)
        if args.holm:
            result['holm'] = {'p': args.holm, 'adjusted_p': holm(args.holm)}
        payload = json.dumps(result, indent=2, allow_nan=False) + '\n'
        if args.output:
            args.output.write_text(payload, encoding='utf-8')
        else:
            print(payload, end='')
        return 0
    except (ImportError, ValueError, OSError, TypeError) as exc:
        print(f'analyze_paired: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
