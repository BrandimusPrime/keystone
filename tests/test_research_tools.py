import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from datetime import datetime, timezone
from io import StringIO
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from keystone_research import (  # noqa: E402
    build_cron_line,
    cadence_report,
    cron_due,
    cron_matches,
    record_scan,
    review_summary,
)

UTC = timezone.utc


def signal(market, instrument, side, when_ns, strength=2.0):
    return {
        "side": side,
        "market": market,
        "pair": instrument,
        "instrument": instrument,
        "units": 1.25,
        "notional": 1000.0,
        "price": 100.0,
        "when": "2026-11-26T10:01:00.000Z",
        "whenNs": str(when_ns),
        "lengthSeconds": 3600,
        "horizon": "48m",
        "length": "1h",
        "strength": strength,
    }


def snapshot(market, signals, markets=None):
    return {
        "desk": "keystone",
        "feed": "databento-live",
        "note": "",
        "seen": 10,
        "next": "2026-11-26T10:05:00Z",
        "strategy": "drift-tstat-v1",
        "schema": "ohlcv-1m",
        "cron": "*/5 * * * *",
        "status": "",
        "scanMarket": market,
        "scanMarkets": markets or [market],
        "deskMarkets": [],
        "asOfMs": 1795687260000,
        "config": {
            "notional": 10000,
            "riskFraction": 0.01,
            "entryZ": 1,
            "horizonBars": 48,
            "holdBars": 24,
            "chunk": 500,
            "seriesCap": 8192,
        },
        "signals": signals,
    }


class ResearchToolTests(unittest.TestCase):
    def test_cron_matches_steps_and_vixie_day_or(self):
        self.assertTrue(cron_matches("*/5 * * * *", datetime(2026, 11, 26, 10, 10, tzinfo=UTC)))
        self.assertFalse(cron_matches("*/5 * * * *", datetime(2026, 11, 26, 10, 11, tzinfo=UTC)))
        self.assertTrue(cron_matches("0 9 1 * 1", datetime(2026, 11, 30, 9, 0, tzinfo=UTC)))
        with self.assertRaises(ValueError):
            cron_matches("61 * * * *", datetime(2026, 11, 26, 10, 0, tzinfo=UTC))

    def test_due_gate_runs_once_and_catches_up_one_missed_schedule(self):
        last = datetime(2026, 11, 26, 10, 0, tzinfo=UTC)
        self.assertFalse(cron_due("*/5 * * * *", datetime(2026, 11, 26, 10, 4, tzinfo=UTC), last))
        self.assertTrue(cron_due("*/5 * * * *", datetime(2026, 11, 26, 10, 7, tzinfo=UTC), last))
        self.assertFalse(cron_due("*/5 * * * *", datetime(2026, 11, 26, 10, 5, tzinfo=UTC), datetime(2026, 11, 26, 10, 5, tzinfo=UTC)))
        self.assertTrue(cron_due("*/5 * * * *", datetime(2026, 11, 26, 10, 10, tzinfo=UTC), None))
        self.assertFalse(cron_due("*/5 * * * *", datetime(2026, 11, 26, 10, 11, tzinfo=UTC), None))

    def test_scan_log_projects_per_market_and_review_replaces_empty_snapshots(self):
        with tempfile.TemporaryDirectory() as temp:
            state = Path(temp)
            start_ns = int(datetime(2026, 11, 26, 10, 1, tzinfo=UTC).timestamp() * 1_000_000_000)
            record_scan(
                state,
                snapshot("GLBX.MDP3", [signal("GLBX.MDP3", "ESZ6", "Long", start_ns)]),
                exit_code=0,
                logged_at=datetime(2026, 11, 26, 10, 2, tzinfo=UTC),
                run_id="run-1",
            )
            record_scan(
                state,
                snapshot("XNAS.ITCH", [signal("XNAS.ITCH", "AAPL", "Short", start_ns, 1.5)]),
                exit_code=0,
                logged_at=datetime(2026, 11, 26, 10, 3, tzinfo=UTC),
                run_id="run-2",
            )
            first = review_summary(state, day="2026-11-26", now=datetime(2026, 11, 26, 10, 4, tzinfo=UTC))
            self.assertEqual(first["scans"], 2)
            self.assertEqual(first["successful_scans"], 2)
            self.assertEqual(first["signal_observations"], 2)
            self.assertEqual(first["active_signals"], 2)
            self.assertEqual(first["side_counts"], {"Long": 1, "Short": 1})
            self.assertEqual(first["strategy"], "drift-tstat-v1")
            self.assertEqual(first["coverage"]["markets_scanned_today"], ["GLBX.MDP3", "XNAS.ITCH"])

            record_scan(
                state,
                snapshot("GLBX.MDP3", []),
                exit_code=0,
                logged_at=datetime(2026, 11, 26, 10, 5, tzinfo=UTC),
                run_id="run-3",
            )
            second = review_summary(state, day="2026-11-26", now=datetime(2026, 11, 26, 10, 6, tzinfo=UTC))
            self.assertEqual(second["scans"], 3)
            self.assertEqual(second["signal_observations"], 2)
            self.assertEqual(second["active_signals"], 1)
            self.assertEqual(second["markets"], {"XNAS.ITCH": 1})

            events = [json.loads(line) for line in (state / "paper-signals.jsonl").read_text().splitlines()]
            self.assertEqual(events[0]["type"], "scan")
            self.assertEqual(events[1]["type"], "signal")
            self.assertEqual(events[1]["strategy"], "drift-tstat-v1")
            self.assertTrue(events[1]["signal_id"])
            book = json.loads((state / "paper-book.json").read_text())
            self.assertEqual(book["markets"]["GLBX.MDP3"]["signals"], [])

    def test_failed_scan_is_logged_without_replacing_last_scored_book(self):
        with tempfile.TemporaryDirectory() as temp:
            state = Path(temp)
            at = datetime(2026, 11, 26, 10, 1, tzinfo=UTC)
            start_ns = int(at.timestamp() * 1_000_000_000)
            record_scan(
                state,
                snapshot("GLBX.MDP3", [signal("GLBX.MDP3", "ESZ6", "Long", start_ns)]),
                exit_code=0,
                logged_at=at,
                run_id="run-good",
            )
            failed = snapshot("GLBX.MDP3", [])
            failed["status"] = "No route to gateway"
            record_scan(
                state,
                failed,
                exit_code=1,
                logged_at=datetime(2026, 11, 26, 10, 2, tzinfo=UTC),
                run_id="run-bad",
                error="route",
            )
            review = review_summary(state, day="2026-11-26", now=datetime(2026, 11, 26, 10, 3, tzinfo=UTC))
            self.assertEqual(review["failed_scans"], 1)
            self.assertEqual(review["active_signals"], 1)
            self.assertTrue(any("failed" in warning.lower() for warning in review["warnings"]))

    def test_gaps_list_uncovered_cron_slots_and_ignore_failed_scans(self):
        with tempfile.TemporaryDirectory() as temp:
            state = Path(temp)
            start_ns = int(datetime(2026, 11, 26, 10, 1, tzinfo=UTC).timestamp() * 1_000_000_000)
            record_scan(
                state,
                snapshot("GLBX.MDP3", [signal("GLBX.MDP3", "ESZ6", "Long", start_ns)]),
                exit_code=0,
                logged_at=datetime(2026, 11, 26, 10, 0, 30, tzinfo=UTC),
                run_id="run-covered",
            )
            failed = snapshot("GLBX.MDP3", [])
            failed["status"] = "No route to gateway"
            record_scan(
                state,
                failed,
                exit_code=1,
                logged_at=datetime(2026, 11, 26, 10, 6, tzinfo=UTC),
                run_id="run-failed",
                error="route",
            )
            report = cadence_report(
                state,
                "0,5,10 10 26 11 *",
                now=datetime(2026, 11, 26, 10, 12, tzinfo=UTC),
            )
            self.assertEqual(report["scheduled_slots"], 3)
            self.assertEqual(report["covered_slots"], 1)
            self.assertEqual(report["missed_slots"], 2)
            self.assertEqual(
                report["missed_minutes"],
                ["2026-11-26T10:05:00Z", "2026-11-26T10:10:00Z"],
            )
            self.assertEqual(report["status"], "stale")
            self.assertTrue(report["due"])
            self.assertFalse(report["pnl_modeled"])
            self.assertNotIn("orders", json.dumps(report["missed_minutes"]))

    def test_gaps_command_prints_the_uncovered_slots(self):
        from keystone_research import main

        with tempfile.TemporaryDirectory() as temp:
            state = Path(temp)
            desk = state / "desk.json"
            desk.write_text(json.dumps({"cron": "0,5,10 10 26 11 *"}), encoding="utf-8")
            start_ns = int(datetime(2026, 11, 26, 10, 1, tzinfo=UTC).timestamp() * 1_000_000_000)
            record_scan(
                state,
                snapshot("GLBX.MDP3", [signal("GLBX.MDP3", "ESZ6", "Long", start_ns)]),
                exit_code=0,
                logged_at=datetime(2026, 11, 26, 10, 0, 30, tzinfo=UTC),
                run_id="run-covered",
            )
            failed = snapshot("GLBX.MDP3", [])
            failed["status"] = "No route to gateway"
            record_scan(
                state,
                failed,
                exit_code=1,
                logged_at=datetime(2026, 11, 26, 10, 6, tzinfo=UTC),
                run_id="run-failed",
                error="route",
            )
            stdout = StringIO()
            with redirect_stdout(stdout):
                code = main(
                    [
                        "gaps",
                        "--desk",
                        str(desk),
                        "--state",
                        str(state),
                        "--as-of",
                        "2026-11-26T10:12:00Z",
                        "--json",
                    ]
                )
            self.assertEqual(code, 0)
            payload = json.loads(stdout.getvalue())
            self.assertEqual(payload["status"], "stale")
            self.assertEqual(payload["missed_slots"], 2)
            self.assertEqual(payload["missed_minutes"][0], "2026-11-26T10:05:00Z")
            self.assertFalse(payload["pnl_modeled"])

    def test_cron_line_uses_desk_cadence_and_research_logger(self):
        line = build_cron_line(
            "*/5 * * * *",
            "/repo/bin/keystone-research",
            "/repo/build/keystone",
            "/home/user/.config/keystone/desk.json",
            "/home/user/.local/share/keystone",
        )
        self.assertTrue(line.startswith("*/5 * * * * "))
        self.assertIn("scan --due", line)
        self.assertIn("--binary", line)
        self.assertIn("--state", line)


if __name__ == "__main__":
    unittest.main()
