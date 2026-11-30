"""Regression checks for the P4 world-shader demand ranking.

Run with either the project venv's pytest or the host runner's Python mode:

    .venv/Scripts/python.exe -m pytest tests/shader_demand_test.py -q
    .venv/Scripts/python.exe tests/shader_demand_test.py
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools" / "shaders"))

import demand_rank  # noqa: E402

WORLD_PACKS = ("terrain", "lighting", "skinning", "sky_water", "blit_post")
EXPECTED_TOP20 = (
    "06aa117c677959b6", "14db34d71a4bc63f", "53fe44bbf0df4169",
    "6b95db62925cd2db", "997083d1e3f0e092", "a47654d2b4aa4571",
    "c157fddc80953f6d", "c2b26bfeb2b3a875", "d8a0ed61a53d04be",
    "f43b6dc2e1479082", "954fb18dd8c81c7c", "cfbba75c4130fea2",
    "032687db8217f4ca", "32e4418ba35e6486", "5e5c1dfefb3d3bbd",
    "5fb795186c472f7a", "6682cb26c1f07dcb", "b13f4d18d59c6458",
    "bda33984324b6334", "c3e5eedb1eacb2fb",
)


def load_json(path: Path) -> dict:
    with path.open(encoding="utf-8") as handle:
        return json.load(handle)


class ShaderDemandTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.demand = load_json(REPO / "docs" / "shader_demand.json")
        cls.coverage = load_json(REPO / "docs" / "shader_coverage.json")
        cls.manifests = {
            pack: load_json(REPO / "source" / "shader_packs" / pack / "manifest.json")
            for pack in WORLD_PACKS
        }

    def test_top20_are_stable_and_explicitly_static(self) -> None:
        rows = self.demand["rows"]
        self.assertEqual([row["rank"] for row in rows[:20]], list(range(1, 21)))
        self.assertEqual(tuple(row["hash"][:16] for row in rows[:20]), EXPECTED_TOP20)
        for row in rows[:20]:
            self.assertEqual(row["status"], "no plan")
            self.assertEqual(row["demand_evidence"]["log_lines"], [])
            self.assertFalse(row["demand_evidence"]["runtime_observed"])
            self.assertEqual(row["demand_evidence"]["evidence_level"], "shipped-only")
            self.assertIn("No runtime-open evidence", row["next_action"])

    def test_counts_agree_with_committed_world_census(self) -> None:
        rows = self.demand["rows"]
        census_hashes = {row[0] for manifest in self.manifests.values()
                         for row in manifest["hashes"]}
        plan_hashes = {row["sha256"] for manifest in self.manifests.values()
                       for row in manifest["plans"]}
        expected_chunks = sum(manifest["chunks"] for manifest in self.manifests.values())
        expected_refused = sum(manifest["coverage"]["refused"]
                               for manifest in self.manifests.values())

        self.assertEqual(self.coverage["total"]["unique_hashes"], 6659)
        self.assertEqual(self.coverage["total"]["chunks"], 10475)
        self.assertEqual(len(census_hashes), 6546)
        self.assertEqual(expected_chunks, 10161)
        self.assertEqual(len(plan_hashes), 691)
        self.assertEqual(expected_refused, 5855)
        self.assertEqual(census_hashes - plan_hashes,
                         {row["hash"] for row in rows if row["status"] == "no plan"})

        counts = self.demand["counts"]
        self.assertEqual(counts["census_hashes_global"], 6659)
        self.assertEqual(counts["census_chunks_global"], 10475)
        self.assertEqual(counts["world_census_hashes"], 6546)
        self.assertEqual(counts["world_census_chunks"], 10161)
        self.assertEqual(counts["world_pack_plans"], 691)
        self.assertEqual(counts["no_plan"], 5855)
        self.assertEqual(counts["plan_only"], 673)
        self.assertEqual(counts["draw_enabled"], 18)
        self.assertEqual(len(rows), 6546)
        self.assertEqual(sum(row["census_chunks"] for row in rows), 10161)
        self.assertEqual(Counter(row["status"] for row in rows),
                         Counter({"no plan": 5855, "plan-only": 673, "draw-enabled": 18}))
        self.assertEqual({row["hash"] for row in rows}, census_hashes)
        for pack in WORLD_PACKS:
            self.assertEqual(sum(row["pack"] == pack for row in rows),
                             self.manifests[pack]["unique_hashes"])

    def test_rank_order_and_evidence_contract(self) -> None:
        rows = self.demand["rows"]
        self.assertEqual([row["rank"] for row in rows], list(range(1, len(rows) + 1)))
        self.assertEqual(sorted(row["evidence_rank"] for row in rows),
                         list(range(1, len(rows) + 1)))
        status_order = demand_rank.STATUS_ORDER

        def work_key(row: dict) -> tuple:
            return (status_order[row["status"]],
                    -len(row["demand_evidence"]["log_lines"]),
                    -row["demand_evidence"]["package_references"],
                    -row["census_chunks"], row["pack"], row["hash"])

        self.assertEqual(rows, sorted(rows, key=work_key))
        for row in rows:
            self.assertIn(row["status"], ("draw-enabled", "plan-only", "no plan"))
            self.assertRegex(row["hash"], r"^[0-9a-f]{64}$")
            self.assertIn(row["package"]["stage"], ("vs", "ps"))
            self.assertIsInstance(row["package"]["index"], int)
            self.assertTrue(row["package"]["name"])
            self.assertTrue(row["demand_evidence"]["archives"])
            self.assertGreaterEqual(row["demand_evidence"]["package_references"], 1)
            self.assertEqual(row["demand_evidence"]["runtime_observed"],
                             bool(row["demand_evidence"]["log_lines"]))
            self.assertTrue(row["next_action"])

    def test_missing_archive_is_a_named_failure(self) -> None:
        with tempfile.TemporaryDirectory() as empty_data:
            with self.assertRaises(demand_rank.DemandRankError) as caught:
                demand_rank.resolve_archives(empty_data)
        self.assertEqual(caught.exception.code, "DEMAND_INPUT_MISSING")
        self.assertIn("Skyrim - Shaders.bsa", caught.exception.message)
        self.assertIn(empty_data, caught.exception.message)


if __name__ == "__main__":
    unittest.main(verbosity=2)
