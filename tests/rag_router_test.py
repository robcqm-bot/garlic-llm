import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pc import rag_assistant as assistant
from pc import rag_router as router
from pc import rag_router_eval as router_eval


class RouterTests(unittest.TestCase):
    def test_domain_and_critical_tier_routing(self):
        res = router.route_query('En SQLite, ¿qué devuelve sum(x) si todo es NULL?')
        self.assertEqual(res['route'], 'hybrid_rag')
        self.assertEqual(res['domain'], 'programming')
        self.assertFalse(res['critical_tier_only'])
        self.assertFalse(res['permission_granted'])

        med = router.route_query('¿Cómo actúan los antibióticos ante una infección bacteriana?')
        self.assertEqual(med['route'], 'hybrid_rag')
        self.assertEqual(med['domain'], 'medicine')
        self.assertTrue(med['critical_tier_only'])

    def test_tool_advisory_never_grants_permission(self):
        calc = router.route_query('Calcula 100 * (1 + 0.05)**3 para este bono.')
        self.assertEqual(calc['route'], 'tool_advisory')
        self.assertEqual(calc['tool_suggestion'], 'calculator')
        self.assertTrue(calc['requires_firewall_gate'])
        self.assertFalse(calc['permission_granted'])

        py = router.route_query('Ejecuta este código Python para verificar la salida.')
        self.assertEqual(py['route'], 'tool_advisory')
        self.assertEqual(py['tool_suggestion'], 'python_sandbox')
        self.assertTrue(py['requires_firewall_gate'])
        self.assertFalse(py['permission_granted'])

        tele = router.route_query('Consulta /health y la temperatura actual de la PS4.')
        self.assertEqual(tele['route'], 'tool_advisory')
        self.assertEqual(tele['tool_suggestion'], 'console_telemetry')
        self.assertFalse(tele['needs_memory_rag'])
        self.assertFalse(tele['permission_granted'])

    def test_abstention_and_out_of_domain_fallback(self):
        abs_res = router.route_query('¿Cuántas ventas hizo mi negocio ayer? No he compartido registros.')
        self.assertEqual(abs_res['route'], 'abstain_missing_data')
        self.assertTrue(abs_res['requires_user_data'])
        self.assertFalse(abs_res['needs_memory_rag'])

        ood = router.route_query('Escribe un poema breve sobre las nubes.')
        self.assertEqual(ood['route'], 'base_fallback')
        self.assertTrue(ood['fell_back_to_base'])
        self.assertIsNone(ood['domain'])
        self.assertFalse(ood['needs_memory_rag'])

    def test_ambiguous_multi_domain_ties_do_not_silently_guess(self):
        amb = router.route_query(
            '¿Cómo mejora la fotosíntesis y los cloroplastos de las leguminosas el rendimiento de los cultivos agrícolas y fertilizantes?'
        )
        self.assertTrue(amb['ambiguous'])
        self.assertEqual(set(amb['candidate_domains'][:2]), {'agriculture', 'botany'})

        tie = router.route_query(
            '¿Cómo influye un transistor MOSFET en circuito electrónico sobre la retroalimentación de un actuador en lazo cerrado?'
        )
        self.assertTrue(tie['ambiguous'])
        self.assertEqual(tie['route'], 'base_fallback')
        self.assertTrue(tie['fell_back_to_base'])
        self.assertIsNone(tie['domain'])

    def test_assistant_auto_route_integration(self):
        from rag_assistant_test import Client, HIT

        c = Client()
        with patch.object(assistant, 'fused', side_effect=AssertionError('abstain must skip retrieval')):
            res = assistant.ask(
                c,
                'unused.sqlite',
                '¿Cuántas ventas hizo mi negocio ayer? No he compartido registros.',
                auto_route=True,
            )
        self.assertEqual(len(c.calls), 1)
        self.assertEqual(res['routing']['route'], 'abstain_missing_data')
        self.assertFalse(res['rag_enabled'])

        c2 = Client()
        with patch.object(assistant, 'fused', return_value=[HIT]) as ret:
            res2 = assistant.ask(
                c2,
                'unused.sqlite',
                '¿Cuándo conviene usar recursividad frente a un bucle en programación?',
                auto_route=True,
                rewrite=False,
            )
        self.assertEqual(res2['routing']['domain'], 'programming')
        self.assertEqual(ret.call_args.args[2], 'programming')

    def test_eval_dataset_passes_and_rejects_bad_schema_or_overwrite(self):
        ds_path = Path(__file__).resolve().parent / 'data' / 'router-heldout-s091.json'
        raw = ds_path.read_bytes()
        report = router_eval.evaluate_dataset(json.loads(raw.decode('utf-8')), raw)
        self.assertEqual(report['summary']['total_cases'], 48)
        self.assertEqual(report['summary']['permission_grants'], 0)
        self.assertEqual(report['summary']['firewall_violations'], 0)
        for q in (
            'No envié todavía los valores de mi glucosa.',
            'Todavía no compartí los registros de mi negocio.',
            'No te pasé mi archivo de lecturas.',
        ):
            r = router.route_query(q)
            self.assertEqual(r['route'], 'abstain_missing_data')
            self.assertTrue(r['requires_user_data'])
            self.assertFalse(r['permission_granted'])
        rev_tele = router.route_query('Muestra el estado y las estadísticas de latencia de la consola PS4.')
        self.assertEqual(rev_tele['route'], 'tool_advisory')
        self.assertEqual(rev_tele['tool_suggestion'], 'console_telemetry')
        amb_half = router.route_query(
            'En carpintería y fabricación industrial, ¿cómo influye el cepillo de carpintero frente a un actuador?'
        )
        self.assertTrue(amb_half['ambiguous'])
        self.assertEqual(set(amb_half['candidate_domains'][:2]), {'carpentry', 'engineering'})
        with self.assertRaises(ValueError):
            router_eval.validate_dataset({'schema_version': 2, 'cases': []})
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'existing.json'
            out.write_text('{}', encoding='utf-8')
            with self.assertRaises(FileExistsError):
                import subprocess
                proc = subprocess.run(
                    [sys.executable, '-m', 'pc.rag_router_eval', '--dataset', str(ds_path), '--out', str(out)],
                    cwd=str(Path(__file__).resolve().parents[1]),
                    capture_output=True,
                    text=True,
                )
                if proc.returncode != 0:
                    raise FileExistsError(proc.stderr)

    def test_s126_router_fixes_and_zero_regressions_on_s091_s095(self):
        ham = router.route_query(
            'En la Babilonia del Código de Hammurabi, ¿cuáles eran las tres clases sociales reconocidas?'
        )
        self.assertEqual(ham['route'], 'hybrid_rag')
        self.assertEqual(ham['domain'], 'history')
        self.assertTrue(ham['needs_memory_rag'])

        mol = router.route_query(
            'Explica cómo se determina la fórmula molecular a partir de la fórmula empírica y la masa molecular.'
        )
        self.assertEqual(mol['route'], 'hybrid_rag')
        self.assertEqual(mol['domain'], 'science')
        self.assertTrue(mol['needs_memory_rag'])

        data_dir = Path(__file__).resolve().parent / 'data'
        s091_raw = (data_dir / 'router-heldout-s091.json').read_bytes()
        s091_rep = router_eval.evaluate_dataset(json.loads(s091_raw.decode('utf-8')), s091_raw)
        self.assertEqual(s091_rep['summary']['total_passed'], 48)

        s095_ds = json.loads((data_dir / 'router-fusion-heldout-s095.json').read_text(encoding='utf-8'))
        s095_norm = {'schema_version': 1, 'cases': s095_ds['router_cases']}
        s095_rep = router_eval.evaluate_dataset(
            s095_norm,
            json.dumps(s095_norm, ensure_ascii=False).encode('utf-8'),
        )
        self.assertEqual(s095_rep['summary']['total_passed'], 24)

        s126_ds = json.loads((data_dir / 'rag-heldout-s126.json').read_text(encoding='utf-8'))
        for case in s126_ds['cases']:
            res = router.route_query(case['question'])
            if case['answerable']:
                self.assertTrue(res['needs_memory_rag'], f"expected RAG for {case['id']}: {res}")
                self.assertEqual(res['domain'], case['domain'], f"domain mismatch for {case['id']}: {res}")
            else:
                self.assertFalse(res['needs_memory_rag'], f"expected no RAG for control {case['id']}: {res}")


if __name__ == '__main__':
    unittest.main()
