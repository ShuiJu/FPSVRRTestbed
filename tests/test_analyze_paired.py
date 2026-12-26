import contextlib
import csv
import importlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools import analyze_paired as analysis


class FormatTests(unittest.TestCase):
    def test_csv_counts_zero_and_missing_and_excludes_controls(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'data.csv'
            with path.open('w', newline='', encoding='utf-8') as file:
                writer = csv.writer(file)
                writer.writerows([
                    ['participant', 'block', 'test', 'reference', 'kind', 'missing_reason'],
                    ['P1', '1', '0', '0', 'comparison', ''],
                    ['P1', '1', 'NA', '3', 'comparison', ''],
                    ['P1', '2', '4', '3', 'comparison', 'late_frame'],
                    ['P1', '', '5', '12', 'same_test', ''],
                    ['P2', '', '', '', 'no_target', ''],
                ])
            people, missing, counts, excluded = analysis.collect(analysis.read_rows(path))
            self.assertEqual(list(people['P1'].values()), [[[0, 0]]])
            self.assertEqual(missing, {'missing_pair': 1, 'late_frame': 1})
            self.assertEqual(counts, {'P1': [1, 3]})
            self.assertEqual(excluded, 2)

    def test_study_json_requires_external_participant(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'data.json'
            path.write_text(json.dumps({'schema': 'vrr.study.v1', 'scheduled': 1, 'session': 'S-1', 'practice': False,
                                        'primary_endpoint': 'on_head_pct',
                                        'trials': [{'trial': 1, 'block': 1, 'kind': 'comparison', 'test': 0, 'reference': None}]}))
            with self.assertRaisesRegex(ValueError, 'participant required'):
                analysis.read_rows(path)
            row, = analysis.read_rows(path, 'P02')
            self.assertEqual(row, ('P02', 'S-1', '1', 0., None, 'missing_pair', False, '1'))
            with self.assertRaisesRegex(ValueError, 'duplicate trial'):
                analysis.collect([row, row])

    def test_json_inputs_require_one_primary_endpoint(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = [Path(tmp) / name for name in ('one.json', 'two.json', 'three.json')]
            for i, (path, endpoint) in enumerate(zip(paths, ('on_head_pct', 'on_head_pct', 'test_preference'))):
                path.write_text(json.dumps({'schema': 'vrr.study.v1', 'scheduled': 0, 'session': f'S-{i}',
                                            'practice': False, 'primary_endpoint': endpoint, 'trials': []}))
            self.assertEqual(analysis.read_inputs(paths[:2], ['P1', 'P2']), [])
            with self.assertRaisesRegex(ValueError, 'primary_endpoint.*test_preference.*on_head_pct'):
                analysis.read_inputs(paths, ['P1', 'P2', 'P3'])
            doc = json.loads(paths[2].read_text())
            del doc['primary_endpoint']
            paths[2].write_text(json.dumps(doc))
            with self.assertRaisesRegex(ValueError, 'requires primary_endpoint'):
                analysis.read_inputs(paths, ['P1', 'P2', 'P3'])

    def test_missing_dependency_rejects_cli_without_output(self):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stderr(io.StringIO()) as stderr:
            output = Path(tmp) / 'should-not-exist.json'
            with patch.object(importlib, 'import_module', side_effect=ModuleNotFoundError):
                self.assertNotEqual(analysis.main(['--binomial', '3', '5', '-o', str(output)]), 0)
            self.assertIn('numpy, scipy', stderr.getvalue())
            self.assertFalse(output.exists())

    def test_holm_planned_family(self):
        self.assertEqual(analysis.holm([.05, .01, .04, None]), [.12, .04, .12, None])
        with self.assertRaises(ValueError):
            analysis.holm([float('nan')])


class ScientificTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.np, cls.stats = analysis.dependencies()
        except ImportError as exc:
            raise unittest.SkipTest(str(exc)) from exc

    def test_t_scipy_golden_and_effect(self):
        np, stats = self.np, self.stats
        a, b = np.array([3, 5, 6, 8, 2]), np.array([1, 4, 2, 6, 3])
        result = analysis.paired_t(np, stats, a-b)
        scipy_result = stats.ttest_rel(a, b)
        self.assertAlmostEqual(result['t'], scipy_result.statistic, places=14)
        self.assertAlmostEqual(result['p'], scipy_result.pvalue, places=14)
        self.assertAlmostEqual(result['d_z'], 1.6 / (3.3 ** .5), places=14)
        self.assertAlmostEqual(result['mean_diff'], 1.6)
        np.testing.assert_allclose(result['ci95'], tuple(scipy_result.confidence_interval()), atol=1e-14)

    def test_wilcoxon_exact_and_tied_ranks_vs_scipy(self):
        np, stats = self.np, self.stats
        plain = np.array([1, 2, -3, 4, 5])
        gold = stats.wilcoxon(plain, method='exact')
        result = analysis.wilcoxon(np, stats, plain)
        self.assertEqual((result['statistic'], result['p']), (gold.statistic, gold.pvalue))
        tied = np.array([0, 1, 1, -2, 2, -3, 4])
        res = analysis.wilcoxon(np, stats, tied)
        gold = stats.wilcoxon(tied[tied != 0], method=stats.PermutationMethod(n_resamples=10_000))
        self.assertEqual((res['statistic'], res['p']), (gold.statistic, gold.pvalue))
        self.assertAlmostEqual(res['r'], (12.5 - 8.5) / 21)
        self.assertEqual(res['zeros_removed'], 1)
        self.assertEqual(res['median_diff'], 1)
        many = np.tile(tied, 6)
        res = analysis.wilcoxon(np, stats, many)
        gold = stats.wilcoxon(many[many != 0], method='asymptotic', correction=False)
        self.assertAlmostEqual(res['p'], gold.pvalue, places=14)
        self.assertAlmostEqual(abs(res['r']), abs(gold.zstatistic) / 36 ** .5, places=14)

    def test_exact_binomial_boundaries_and_guard(self):
        for k, n in [(0, 10), (10, 10), (7, 10)]:
            result = analysis.exact_binomial(self.stats, k, n, independent=True)
            gold = self.stats.binomtest(k, n)
            self.assertAlmostEqual(result['p'], gold.pvalue)
            self.assertEqual(result['ci95'], list(gold.proportion_ci(method='exact')))
        self.assertAlmostEqual(analysis.exact_binomial(self.stats, 0, 10, independent=True)['ci95'][1], 1 - .025**.1)
        self.assertEqual(analysis.exact_binomial(self.stats, 3, 10)['status'], 'NA')
        self.assertEqual(analysis.exact_binomial(self.stats, 0, 0, independent=True)['status'], 'NA')

    def test_wilcoxon_checks_zero_variance_after_discarding_zeros(self):
        result = analysis.wilcoxon(self.np, self.stats, self.np.array([0, 5, 5]))
        self.assertEqual((result['status'], result['reason'], result['n_nonzero'], result['zeros_removed']),
                         ('NA', 'zero variance', 2, 1))
        self.assertIsNone(result['p'])

    def test_degenerate_and_single_person(self):
        for values in ([0, 0, 0], [1, 1, 1], [1], []):
            diff = self.np.array(values)
            self.assertEqual(analysis.paired_t(self.np, self.stats, diff)['status'], 'NA')
            self.assertEqual(analysis.wilcoxon(self.np, self.stats, diff)['status'], 'NA')
        rows = [('P1', '', '1', 0, 0, '', False, '')]
        res = analysis.analyze(self.np, self.stats, rows, 'mean', 't', 42)
        self.assertEqual(res['n'], 1)
        self.assertEqual(res['participants'][0]['diff'], 0)
        self.assertEqual(res['bootstrap']['status'], 'NA')
        res = analysis.analyze(self.np, self.stats, rows * 19, 'p95', 't', 42)
        self.assertEqual(res['participants'][0]['status'], 'NA')
        res = analysis.analyze(self.np, self.stats, rows * 20, 'p95', 't', 42)
        self.assertEqual(res['participants'][0]['status'], 'exploratory')

    def test_bootstrap_seed_people_then_blocks(self):
        np = self.np
        # Balanced within each synthetic block; one participant has more events.
        rows = [('P1', 'A', '1', 1, 0, '', False, '')] * 10 + [('P1', 'B', '1', 3, 0, '', False, '')] * 10
        rows += [('P2', 'C', '1', 9, 0, '', False, '')]
        result = analysis.analyze(np, self.stats, rows, 'mean', 't', 67)
        boot = result['bootstrap']
        self.assertEqual(result['paired_t']['mean_diff'], 5.5)  # not pooled across rows
        self.assertEqual(boot['replicates'], 10_000)
        self.assertEqual(boot['seed'], 67)
        # Hand enumeration: drawing P1 twice with both low blocks gives 1; P2 twice gives 9.
        self.assertEqual(boot['mean_diff_ci95'], [1.5, 9.0])
        self.assertIsNone(boot['d_z_ci95'])
        self.assertIn('zero variance', boot['d_z_na_reason'])
        self.assertEqual(boot, analysis.analyze(np, self.stats, rows, 'mean', 't', 67)['bootstrap'])

    def test_bootstrap_effect_ci_against_independent_resampling(self):
        import statistics

        np = self.np
        n = 12
        people = [[np.array([[float(i), 0.]])] for i in range(1, n+1)]
        effect = analysis.hierarchical_bootstrap(np, people, 'mean', 32)
        rng = np.random.default_rng(32)
        draws = rng.integers(1, n+1, size=(10_000, n)).tolist()
        gold = [statistics.mean(draw) / statistics.stdev(draw) for draw in draws]
        np.testing.assert_allclose(effect['d_z_ci95'], np.quantile(gold, [.025, .975]), atol=1e-14)
        self.assertIsNone(effect['d_z_na_reason'])
        self.assertEqual(analysis.hierarchical_bootstrap(np, [[np.array([[0., 0.]])]] * 2, 'mean', 32)['reason'],
                         'all differences zero')
