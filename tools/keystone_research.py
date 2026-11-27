#!/usr/bin/env python3
"""Read-only scan runner and paper-signal journal for Keystone."""
from __future__ import annotations

import argparse
import datetime as dt
import fcntl
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
import uuid
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_STATE = Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local/share"))) / "keystone"
DEFAULT_DESK = Path(os.environ.get("KEYSTONE_DESK", str(Path.home() / ".config/keystone/desk.json")))
EVENT_LOG = "paper-signals.jsonl"
BOOK_FILE = "paper-book.json"
UTC = dt.timezone.utc


def _parse_field(expression: str, minimum: int, maximum: int) -> set[int]:
    values: set[int] = set()
    if not expression.strip():
        raise ValueError("empty cron field")
    for part in expression.split(","):
        if not part:
            raise ValueError("empty cron list item")
        step = 1
        if "/" in part:
            base, step_text = part.split("/", 1)
            try:
                step = int(step_text)
            except ValueError as exc:
                raise ValueError(f"invalid cron step: {part}") from exc
            if step <= 0:
                raise ValueError(f"invalid cron step: {part}")
        else:
            base = part
        if base == "*":
            low, high = minimum, maximum
        elif "-" in base:
            pieces = base.split("-")
            if len(pieces) != 2:
                raise ValueError(f"invalid cron range: {part}")
            try:
                low, high = (int(piece) for piece in pieces)
            except ValueError as exc:
                raise ValueError(f"invalid cron range: {part}") from exc
        else:
            try:
                low = int(base)
            except ValueError as exc:
                raise ValueError(f"invalid cron value: {part}") from exc
            high = maximum if "/" in part else low
        if low < minimum or high > maximum or low > high:
            raise ValueError(f"cron field out of range: {part}")
        values.update(range(low, high + 1, step))
    return values


def _compile_cron(expression: str) -> tuple[list[str], list[set[int]]]:
    parts = expression.split()
    if len(parts) != 5:
        raise ValueError("cron must have five fields: minute hour day month weekday")
    bounds = ((0, 59), (0, 23), (1, 31), (1, 12), (0, 7))
    fields = [_parse_field(part, low, high) for part, (low, high) in zip(parts, bounds)]
    return parts, fields


def _matches_compiled(parts: list[str], fields: list[set[int]], when: dt.datetime) -> bool:
    minute, hour, day, month, weekday = fields
    cron_weekday = (when.weekday() + 1) % 7  # cron: Sunday=0 (or 7)
    day_matches = when.day in day
    weekday_matches = cron_weekday in weekday or (cron_weekday == 0 and 7 in weekday)
    dom_star = parts[2].strip() == "*"
    dow_star = parts[4].strip() == "*"
    if not dom_star and not dow_star:
        calendar_day_matches = day_matches or weekday_matches
    else:
        calendar_day_matches = day_matches and weekday_matches
    return (
        when.minute in minute
        and when.hour in hour
        and when.month in month
        and calendar_day_matches
    )


def cron_matches(expression: str, when: dt.datetime) -> bool:
    """Match the five-field numeric cron syntax Keystone already accepts."""
    parts, fields = _compile_cron(expression)
    return _matches_compiled(parts, fields, when)


def _floor_minute(when: dt.datetime) -> dt.datetime:
    return when.replace(second=0, microsecond=0)


def _next_cron_after(expression: str, after: dt.datetime) -> dt.datetime | None:
    parts, fields = _compile_cron(expression)
    cursor = _floor_minute(after)
    for _ in range(366 * 24 * 60):
        cursor += dt.timedelta(minutes=1)
        if _matches_compiled(parts, fields, cursor):
            return cursor
    return None


def cron_due(expression: str, now: dt.datetime, last_run: dt.datetime | None) -> bool:
    """Return whether one scheduled run is pending at or before ``now``."""
    current = _floor_minute(now)
    parts, fields = _compile_cron(expression)
    if last_run is None:
        return _matches_compiled(parts, fields, current)
    previous = _floor_minute(last_run)
    if previous.tzinfo != current.tzinfo:
        if previous.tzinfo is not None and current.tzinfo is not None:
            previous = previous.astimezone(current.tzinfo)
        elif previous.tzinfo is not None:
            previous = previous.replace(tzinfo=None)
        else:
            previous = previous.replace(tzinfo=current.tzinfo)
    if previous >= current:
        return False
    following = _next_cron_after(expression, previous)
    return following is not None and following <= current


def read_desk(path: str | Path | None) -> dict[str, Any]:
    if not path:
        return {"cron": "*/1 * * * *"}
    desk_path = Path(path).expanduser()
    if not desk_path.exists():
        return {"cron": "*/1 * * * *"}
    try:
        value = json.loads(desk_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ValueError(f"cannot read Keystone desk {desk_path}: {exc}") from exc
    if not isinstance(value, dict):
        raise ValueError(f"Keystone desk must be a JSON object: {desk_path}")
    value.setdefault("cron", "*/1 * * * *")
    _compile_cron(str(value["cron"]))
    return value


def _as_utc(value: dt.datetime | str | None) -> dt.datetime:
    if value is None:
        return dt.datetime.now(UTC)
    if isinstance(value, str):
        parsed = dt.datetime.fromisoformat(value.replace("Z", "+00:00"))
    else:
        parsed = value
    if parsed.tzinfo is None:
        parsed = parsed.astimezone()
    return parsed.astimezone(UTC)


def _iso_utc(value: dt.datetime | str | None = None) -> str:
    return _as_utc(value).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def _write_atomic(path: Path, contents: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + f".{os.getpid()}.tmp")
    descriptor = os.open(temporary, os.O_CREAT | os.O_TRUNC | os.O_WRONLY, 0o600)
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(contents)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
        os.chmod(path, 0o600)
    finally:
        try:
            temporary.unlink()
        except FileNotFoundError:
            pass


def _append_events(path: Path, events: list[dict[str, Any]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor = os.open(path, os.O_CREAT | os.O_APPEND | os.O_WRONLY, 0o600)
    try:
        fcntl.flock(descriptor, fcntl.LOCK_EX)
        for event in events:
            payload = (json.dumps(event, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")
            view = memoryview(payload)
            while view:
                written = os.write(descriptor, view)
                view = view[written:]
        os.fsync(descriptor)
    finally:
        fcntl.flock(descriptor, fcntl.LOCK_UN)
        os.close(descriptor)


def _signal_id(strategy: str, signal: dict[str, Any]) -> str:
    identity = "\0".join(
        (
            strategy,
            str(signal.get("market", "")),
            str(signal.get("instrument", signal.get("symbol", ""))),
            str(signal.get("side", "")),
            str(signal.get("whenNs", signal.get("when", ""))),
        )
    )
    return hashlib.sha256(identity.encode("utf-8")).hexdigest()[:24]


def _update_book(state_dir: Path, event: dict[str, Any], signals: list[dict[str, Any]]) -> None:
    path = state_dir / BOOK_FILE
    try:
        current = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    except (OSError, json.JSONDecodeError):
        current = {}
    markets = current.get("markets")
    if not isinstance(markets, dict):
        markets = {}

    scanned_market = str(event.get("scanned_market", ""))
    if scanned_market:
        targets = [scanned_market]
    else:
        targets = [str(name) for name in event.get("scan_markets", []) if str(name)]
        if not targets:
            targets = sorted({str(row.get("market", "")) for row in signals if row.get("market")})
    for market in targets:
        markets[market] = {
            "scanned_at": event["logged_at"],
            "feed": event.get("feed", ""),
            "note": event.get("note", ""),
            "signals": [row for row in signals if str(row.get("market", "")) == market],
        }

    book = {
        "desk": "keystone",
        "view": "paper-scored-book",
        "updated_at": event["logged_at"],
        "strategy": event.get("strategy", ""),
        "schema": event.get("schema", ""),
        "config": event.get("config", {}),
        "markets": markets,
    }
    _write_atomic(path, (json.dumps(book, indent=2, sort_keys=True) + "\n").encode("utf-8"))


def record_scan(
    state_dir: str | Path,
    document: dict[str, Any],
    exit_code: int,
    logged_at: dt.datetime | str | None = None,
    run_id: str | None = None,
    error: str = "",
) -> dict[str, Any]:
    """Append one run and its scored rows; update the latest per-market view."""
    state = Path(state_dir).expanduser()
    timestamp = _iso_utc(logged_at)
    run_id = run_id or uuid.uuid4().hex
    signals_value = document.get("signals", [])
    signals = [row for row in signals_value if isinstance(row, dict)] if isinstance(signals_value, list) else []
    status = str(document.get("status", ""))
    successful = exit_code == 0 and not status
    scan_markets = document.get("scanMarkets", [])
    if not isinstance(scan_markets, list):
        scan_markets = []
    desk_markets = document.get("deskMarkets", [])
    if not isinstance(desk_markets, list):
        desk_markets = []
    scan_symbols = document.get("scanSymbols", [])
    if not isinstance(scan_symbols, list):
        scan_symbols = []
    config = document.get("config", {})
    if not isinstance(config, dict):
        config = {}
    event = {
        "type": "scan",
        "run_id": run_id,
        "logged_at": timestamp,
        "exit_code": int(exit_code),
        "successful": successful,
        "feed": str(document.get("feed", "unknown")),
        "note": str(document.get("note", "")),
        "status": status,
        "error": str(error)[:500],
        "scanned_market": str(document.get("scanMarket", "")),
        "scan_markets": [str(item) for item in scan_markets],
        "scan_symbols": [str(item) for item in scan_symbols],
        "desk_markets": [str(item) for item in desk_markets if str(item)],
        "strategy": str(document.get("strategy", "")),
        "schema": str(document.get("schema", "")),
        "cron": str(document.get("cron", "")),
        "config": config,
        "seen": int(document.get("seen", 0) or 0),
        "signal_count": len(signals) if successful else 0,
        "as_of_ms": float(document.get("asOfMs", 0) or 0),
        "chunk_from": int(document.get("chunkFrom", 0) or 0),
        "chunk_to": int(document.get("chunkTo", 0) or 0),
        "chunk_total": int(document.get("chunkTotal", 0) or 0),
        "live": bool(document.get("live", False)),
        "next": str(document.get("next", "")),
    }
    records = [event]
    if successful:
        for row in signals:
            records.append(
                {
                    "type": "signal",
                    "run_id": run_id,
                    "logged_at": timestamp,
                    "signal_id": _signal_id(event["strategy"], row),
                    "strategy": event["strategy"],
                    "schema": event["schema"],
                    "signal": row,
                }
            )
    _append_events(state / EVENT_LOG, records)
    if successful:
        _update_book(state, event, signals)
    return event


def _read_events(state_dir: str | Path) -> tuple[list[dict[str, Any]], int]:
    path = Path(state_dir).expanduser() / EVENT_LOG
    if not path.exists():
        return [], 0
    events: list[dict[str, Any]] = []
    malformed = 0
    with path.open("r", encoding="utf-8") as stream:
        for line in stream:
            if not line.strip():
                continue
            try:
                row = json.loads(line)
            except json.JSONDecodeError:
                malformed += 1
                continue
            if isinstance(row, dict):
                events.append(row)
            else:
                malformed += 1
    return events, malformed


def _signal_expiry_ms(signal: dict[str, Any]) -> int | None:
    try:
        when_ns = int(signal.get("whenNs", 0))
        length_seconds = int(signal.get("lengthSeconds", 0))
    except (TypeError, ValueError):
        return None
    if when_ns <= 0 or length_seconds <= 0:
        return None
    return when_ns // 1_000_000 + length_seconds * 1000


def review_summary(
    state_dir: str | Path,
    day: str | dt.date | None = None,
    now: dt.datetime | None = None,
) -> dict[str, Any]:
    """Review scans and the latest unexpired signal snapshot per market."""
    current = _as_utc(now)
    if day is None:
        review_day = current.date()
    elif isinstance(day, dt.date):
        review_day = day
    else:
        review_day = dt.date.fromisoformat(str(day))
    if review_day == current.date():
        cutoff = current
    else:
        cutoff = dt.datetime.combine(review_day, dt.time.max, tzinfo=UTC)

    events, malformed = _read_events(state_dir)
    dated_runs: list[dict[str, Any]] = []
    signal_events_by_run: dict[str, list[dict[str, Any]]] = {}
    signal_observations: list[dict[str, Any]] = []
    for event in events:
        try:
            event_time = _as_utc(str(event.get("logged_at", "")))
        except (TypeError, ValueError):
            malformed += 1
            continue
        event["_parsed_time"] = event_time
        if event.get("type") == "signal":
            signal_events_by_run.setdefault(str(event.get("run_id", "")), []).append(event)
            if event_time.date() == review_day:
                signal_observations.append(event)
        elif event.get("type") == "scan":
            if event_time.date() == review_day:
                dated_runs.append(event)

    snapshots: dict[str, dict[str, Any]] = {}
    historical_runs = [
        event for event in events
        if event.get("type") == "scan"
        and isinstance(event.get("_parsed_time"), dt.datetime)
        and event["_parsed_time"] <= cutoff
        and event.get("successful", int(event.get("exit_code", 1)) == 0)
    ]
    historical_runs.sort(key=lambda event: event["_parsed_time"])
    for run in historical_runs:
        run_id = str(run.get("run_id", ""))
        run_signals = [
            item.get("signal", {})
            for item in signal_events_by_run.get(run_id, [])
            if isinstance(item.get("signal"), dict)
        ]
        scanned_market = str(run.get("scanned_market", ""))
        if scanned_market:
            targets = [scanned_market]
        else:
            targets = [str(name) for name in run.get("scan_markets", []) if str(name)]
            if not targets:
                targets = sorted({str(row.get("market", "")) for row in run_signals if row.get("market")})
        for market in targets:
            snapshots[market] = {
                "scanned_at": run.get("logged_at", ""),
                "feed": run.get("feed", ""),
                "note": run.get("note", ""),
                "strategy": run.get("strategy", ""),
                "schema": run.get("schema", ""),
                "signals": [row for row in run_signals if str(row.get("market", "")) == market],
            }

    cutoff_ms = int(cutoff.timestamp() * 1000)
    active: list[dict[str, Any]] = []
    for market, snapshot in snapshots.items():
        for row in snapshot["signals"]:
            expiry = _signal_expiry_ms(row)
            if expiry is None or expiry < cutoff_ms:
                continue
            active.append(
                {
                    **row,
                    "market": str(row.get("market", market)),
                    "scanned_at": snapshot["scanned_at"],
                    "feed": snapshot["feed"],
                    "strategy": snapshot["strategy"],
                }
            )
    active.sort(key=lambda row: (-float(row.get("strength", 0) or 0), str(row.get("market", "")), str(row.get("instrument", ""))))

    successful_runs = [event for event in dated_runs if event.get("successful", int(event.get("exit_code", 1)) == 0)]
    failed_runs = [event for event in dated_runs if event not in successful_runs]
    feeds: dict[str, int] = {}
    scanned_markets: set[str] = set()
    market_slices: set[tuple[str, int, int, int]] = set()
    for event in successful_runs:
        market = str(event.get("scanned_market", ""))
        if market:
            scanned_markets.add(market)
            market_slices.add((market, int(event.get("chunk_from", 0)), int(event.get("chunk_to", 0)), int(event.get("chunk_total", 0))))
        else:
            targets = [str(name) for name in event.get("scan_markets", []) if str(name)]
            for target in targets:
                scanned_markets.add(target)
                market_slices.add((target, 0, 0, 0))
    for event in dated_runs:
        feed = str(event.get("feed", "unknown"))
        feeds[feed] = feeds.get(feed, 0) + 1
    side_counts: dict[str, int] = {}
    market_counts: dict[str, int] = {}
    for row in active:
        side = str(row.get("side", "Unknown"))
        market = str(row.get("market", "Unknown"))
        side_counts[side] = side_counts.get(side, 0) + 1
        market_counts[market] = market_counts.get(market, 0) + 1

    distinct_ids = {str(event.get("signal_id", "")) for event in signal_observations}
    distinct_ids.discard("")
    warnings: list[str] = []
    if not dated_runs:
        warnings.append("No scan runs recorded for this UTC day.")
    if failed_runs:
        warnings.append(f"{len(failed_runs)} scan run(s) failed; inspect status/error fields in the paper log.")
    if feeds.get("sample", 0):
        warnings.append("Sample tape was used; sample rows are not market observations.")
    if malformed:
        warnings.append(f"Skipped {malformed} malformed paper-log line(s).")
    if not active:
        warnings.append("No unexpired scored rows in the latest per-market snapshots.")

    latest = historical_runs[-1] if historical_runs else {}
    known_markets = latest.get("desk_markets") or latest.get("scan_markets", [])
    if not isinstance(known_markets, list):
        known_markets = []
    coverage = {
        "market_slices": len(market_slices),
        "markets_scanned_today": sorted(scanned_markets),
        "known_markets": sorted({str(name) for name in known_markets if str(name)}),
    }
    latest_slice = {
        "market": str(latest.get("scanned_market", "")),
        "from": int(latest.get("chunk_from", 0) or 0),
        "to": int(latest.get("chunk_to", 0) or 0),
        "total": int(latest.get("chunk_total", 0) or 0),
        "symbol_count": len(latest.get("scan_symbols", [])),
    }
    return {
        "day": review_day.isoformat(),
        "as_of": cutoff.isoformat(timespec="seconds").replace("+00:00", "Z"),
        "scans": len(dated_runs),
        "successful_scans": len(successful_runs),
        "failed_scans": len(failed_runs),
        "feeds": feeds,
        "signal_observations": len(signal_observations),
        "distinct_signals": len(distinct_ids),
        "active_signals": len(active),
        "side_counts": side_counts,
        "markets": market_counts,
        "top_signals": active[:10],
        "strategy": str(latest.get("strategy", "")),
        "schema": str(latest.get("schema", "")),
        "latest_scan_at": str(latest.get("logged_at", "")),
        "coverage": coverage,
        "latest_slice": latest_slice,
        "warnings": warnings,
        "paper_only": True,
        "pnl_modeled": False,
    }


def _clock(now: dt.datetime | str | None) -> dt.datetime:
    if now is None or now == "":
        return dt.datetime.now().astimezone()
    if isinstance(now, str):
        return _as_utc(now)
    if now.tzinfo is None:
        return now.astimezone()
    return now


def _on_clock(value: dt.datetime | str, clock: dt.datetime) -> dt.datetime:
    return _as_utc(value).astimezone(clock.tzinfo)


def _scheduled_minutes(expression: str, start: dt.datetime, end: dt.datetime) -> list[dt.datetime]:
    parts, fields = _compile_cron(expression)
    cursor = _floor_minute(start)
    end_floor = _floor_minute(end)
    slots: list[dt.datetime] = []
    while cursor <= end_floor:
        if _matches_compiled(parts, fields, cursor):
            slots.append(cursor)
        cursor += dt.timedelta(minutes=1)
    return slots


def cadence_report(
    state_dir: str | Path,
    expression: str,
    now: dt.datetime | str | None = None,
) -> dict[str, Any]:
    """Scheduled minutes today with no successful scan in that slot's window.

    A slot is covered only when a successful paper-log scan falls in
    ``[slot, next slot)``. Failed runs do not cover a slot. This does not
    scan, edit a crontab, or model fills.
    """
    clock = _clock(now)
    day_start = clock.replace(hour=0, minute=0, second=0, microsecond=0)
    slots = _scheduled_minutes(expression, day_start, clock)
    events, _malformed = _read_events(state_dir)
    success_times: list[dt.datetime] = []
    last_success: dt.datetime | None = None
    for event in events:
        if event.get("type") != "scan":
            continue
        try:
            event_time = _on_clock(str(event.get("logged_at", "")), clock)
        except (TypeError, ValueError):
            continue
        if event_time > clock:
            continue
        successful = event.get("successful", int(event.get("exit_code", 1)) == 0 and not event.get("status"))
        if not successful:
            continue
        if last_success is None or event_time >= last_success:
            last_success = event_time
        if event_time >= day_start:
            success_times.append(event_time)

    missed: list[dt.datetime] = []
    covered = 0
    for slot in slots:
        following = _next_cron_after(expression, slot)
        if following is None:
            following = slot + dt.timedelta(days=366)
        if any(slot <= stamp < following for stamp in success_times):
            covered += 1
        else:
            missed.append(slot)

    if last_success is None and missed:
        status = "never"
    elif len(missed) > 1:
        status = "stale"
    elif len(missed) == 1:
        status = "due"
    else:
        status = "fresh"
    shown = missed[:24]
    return {
        "day": clock.date().isoformat(),
        "as_of": _iso_utc(clock),
        "cron": expression,
        "scheduled_slots": len(slots),
        "covered_slots": covered,
        "missed_slots": len(missed),
        "missed_minutes": [_iso_minute(slot) for slot in shown],
        "missed_truncated": len(missed) > len(shown),
        "last_success_at": _iso_utc(last_success) if last_success else "",
        "due": bool(missed),
        "status": status,
        "paper_only": True,
        "pnl_modeled": False,
    }


def _iso_minute(when: dt.datetime) -> str:
    return when.astimezone(UTC).isoformat(timespec="seconds").replace("+00:00", "Z")


def render_review(summary: dict[str, Any]) -> str:
    feed_text = ", ".join(f"{name}={count}" for name, count in sorted(summary["feeds"].items())) or "none"
    sides = ", ".join(f"{name} {count}" for name, count in sorted(summary["side_counts"].items())) or "none"
    markets = ", ".join(f"{name} {count}" for name, count in sorted(summary["markets"].items())) or "none"
    coverage = summary["coverage"]
    scanned = ", ".join(coverage["markets_scanned_today"]) or "none"
    known = ", ".join(coverage["known_markets"]) or "unknown"
    latest_slice = summary["latest_slice"]
    lines = [
        f"Keystone daily review — {summary['day']} UTC (as of {summary['as_of']})",
        f"Scans: {summary['successful_scans']}/{summary['scans']} successful; failed={summary['failed_scans']}; feed={feed_text}",
        f"Signal log: {summary['signal_observations']} observations, {summary['distinct_signals']} distinct setups",
        f"Scored book: {summary['active_signals']} unexpired rows; sides={sides}; markets={markets}",
        f"Coverage: {coverage['market_slices']} market slice(s) across {scanned}; known/configured universe={known}",
    ]
    if latest_slice["market"]:
        if latest_slice["total"] > 0:
            lines.append(f"Latest slice: {latest_slice['market']} instruments {latest_slice['from']}–{latest_slice['to']} of {latest_slice['total']}")
        else:
            lines.append(f"Latest slice: {latest_slice['market']} all-symbols request")
    if summary.get("strategy"):
        lines.append(f"Model: {summary['strategy']} on {summary.get('schema') or 'unknown schema'}")
    lines.append("Top scores:")
    if summary["top_signals"]:
        for row in summary["top_signals"]:
            lines.append(
                "  {side} {instrument} {market} strength={strength:.2f} ref={price} horizon={horizon} hold={length}".format(
                    side=row.get("side", "?"),
                    instrument=row.get("instrument", "?"),
                    market=row.get("market", "?"),
                    strength=float(row.get("strength", 0) or 0),
                    price=row.get("price", "?"),
                    horizon=row.get("horizon", "?"),
                    length=row.get("length", "?"),
                )
            )
    else:
        lines.append("  none")
    lines.append("Paper log records signal observations only; it does not model fills or P&L.")
    for warning in summary["warnings"]:
        lines.append(f"WARNING: {warning}")
    return "\n".join(lines)


def render_cadence(report: dict[str, Any]) -> str:
    lines = [
        f"Keystone cadence — {report['day']} (as of {report['as_of']})",
        f"Cron: {report['cron']}",
        (
            f"Slots: {report['covered_slots']}/{report['scheduled_slots']} covered; "
            f"missed={report['missed_slots']}; status={report['status']}"
        ),
    ]
    if report.get("last_success_at"):
        lines.append(f"Last success: {report['last_success_at']}")
    if report["missed_minutes"]:
        shown = ", ".join(report["missed_minutes"])
        if report.get("missed_truncated"):
            shown += f" (+{report['missed_slots'] - len(report['missed_minutes'])} more)"
        lines.append(f"Missed: {shown}")
    lines.append("Paper log only. This does not scan, edit the crontab, or model fills or P&L.")
    return "\n".join(lines)


def build_cron_line(expression: str, wrapper: str, binary: str, desk: str, state: str) -> str:
    _compile_cron(expression)
    command = [wrapper, "scan", "--due", "--binary", binary, "--desk", desk, "--state", state]
    return expression + " " + " ".join(shlex.quote(argument) for argument in command)


def _default_binary() -> str:
    candidate = ROOT / "build" / "keystone"
    if candidate.is_file() and os.access(candidate, os.X_OK):
        return str(candidate)
    installed = shutil.which("keystone")
    if installed:
        return installed
    raise ValueError("Keystone binary not found; build the project or pass --binary")


def _default_wrapper() -> str:
    installed = shutil.which("keystone-research")
    if installed:
        return installed
    candidate = ROOT / "bin" / "keystone-research"
    return str(candidate)


def _last_run_path(state_dir: Path) -> Path:
    return state_dir / "research-last-run.json"


def _read_last_run(state_dir: Path) -> dt.datetime | None:
    try:
        payload = json.loads(_last_run_path(state_dir).read_text(encoding="utf-8"))
        value = payload.get("last_attempt_local")
        return dt.datetime.fromisoformat(value) if value else None
    except (OSError, json.JSONDecodeError, TypeError, ValueError):
        return None


def _write_last_run(state_dir: Path, when: dt.datetime) -> None:
    payload = {"last_attempt_local": when.isoformat(timespec="minutes")}
    _write_atomic(_last_run_path(state_dir), (json.dumps(payload, indent=2) + "\n").encode("utf-8"))


def _run_binary(binary: str, desk: str | None, state: Path, timeout: int) -> tuple[dict[str, Any], int, str, str]:
    command = [binary, "scan", "--json", "--state", str(state)]
    if desk:
        command.extend(["--file", desk])
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=timeout, check=False)
        stderr = result.stderr.strip()
        try:
            document = json.loads(result.stdout)
            if not isinstance(document, dict):
                raise ValueError("Keystone output is not a JSON object")
        except (json.JSONDecodeError, ValueError) as exc:
            return {}, result.returncode or 1, stderr or f"invalid Keystone JSON output: {exc}", result.stdout
        return document, result.returncode, stderr, result.stdout
    except (OSError, subprocess.TimeoutExpired) as exc:
        return {}, 1, str(exc), ""


def run_scan(args: argparse.Namespace) -> int:
    state = Path(args.state).expanduser()
    state.mkdir(parents=True, exist_ok=True)
    binary = args.binary or _default_binary()
    desk = str(Path(args.desk).expanduser()) if args.desk else None
    desk_data = read_desk(desk)
    lock_stream = None
    scheduled_minute: dt.datetime | None = None
    if args.due:
        lock_path = state / "research-cron.lock"
        lock_stream = lock_path.open("a", encoding="utf-8")
        fcntl.flock(lock_stream.fileno(), fcntl.LOCK_EX)
        scheduled_minute = _floor_minute(dt.datetime.now())
        last = _read_last_run(state)
        if not cron_due(str(desk_data["cron"]), scheduled_minute, last):
            print(f"Keystone scan not due ({desk_data['cron']}); no feed request made.")
            fcntl.flock(lock_stream.fileno(), fcntl.LOCK_UN)
            lock_stream.close()
            return 0

    try:
        document, exit_code, stderr, raw_output = _run_binary(binary, desk, state, args.timeout)
        logged_at = dt.datetime.now(UTC)
        generic_error = ""
        if not document:
            generic_error = stderr or "Keystone returned no machine-readable scan result"
        event = record_scan(
            state,
            document,
            exit_code,
            logged_at=logged_at,
            error=generic_error,
        )
        if args.raw_json and raw_output:
            sys.stdout.write(raw_output)
        else:
            print(
                "scan {run} exit={code} feed={feed} market={market} signals={count} log={log}".format(
                    run=event["run_id"],
                    code=event["exit_code"],
                    feed=event["feed"],
                    market=event["scanned_market"] or ",".join(event["scan_markets"]) or "unknown",
                    count=event["signal_count"],
                    log=state / EVENT_LOG,
                )
            )
        if stderr:
            print(stderr, file=sys.stderr)
        if args.due and scheduled_minute is not None:
            _write_last_run(state, scheduled_minute)
        return exit_code if exit_code != 0 else (1 if event["status"] else 0)
    finally:
        if lock_stream is not None:
            fcntl.flock(lock_stream.fileno(), fcntl.LOCK_UN)
            lock_stream.close()


def run_review(args: argparse.Namespace) -> int:
    try:
        summary = review_summary(args.state, day=args.date)
    except ValueError as exc:
        print(str(exc), file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(summary, indent=2, sort_keys=True))
    else:
        print(render_review(summary))
    return 0


def run_gaps(args: argparse.Namespace) -> int:
    try:
        desk = read_desk(args.desk)
        report = cadence_report(args.state, str(desk["cron"]), now=args.as_of)
    except ValueError as exc:
        print(str(exc), file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        print(render_cadence(report))
    return 0


def run_cron(args: argparse.Namespace) -> int:
    try:
        desk = read_desk(args.desk)
        binary = args.binary or _default_binary()
        line = build_cron_line(
            str(desk["cron"]),
            args.wrapper or _default_wrapper(),
            binary,
            str(Path(args.desk).expanduser()) if args.desk else str(DEFAULT_DESK),
            str(Path(args.state).expanduser()),
        )
    except (OSError, ValueError) as exc:
        print(str(exc), file=sys.stderr)
        return 2
    print("# Add with `crontab -e`; this scan only logs signals and never places orders.")
    print(line)
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Run Keystone scans and review paper signals (read-only).")
    subparsers = parser.add_subparsers(dest="command", required=True)

    scan = subparsers.add_parser("scan", help="run one Keystone scan and append its scored rows")
    scan.add_argument("--binary", help="Keystone executable; defaults to build/keystone or PATH")
    scan.add_argument("--desk", default=str(DEFAULT_DESK), help="desk JSON path")
    scan.add_argument("--state", default=str(DEFAULT_STATE), help="local Keystone state directory")
    scan.add_argument("--due", action="store_true", help="skip unless the desk cron is due; safe for minute systemd timers")
    scan.add_argument("--timeout", type=int, default=55, help="maximum seconds for a scan subprocess")
    scan.add_argument("--raw-json", action="store_true", help="also print the scanner JSON instead of a one-line summary")
    scan.set_defaults(handler=run_scan)

    review = subparsers.add_parser("review", help="summarize today's paper log and latest scored book")
    review.add_argument("--state", default=str(DEFAULT_STATE), help="local Keystone state directory")
    review.add_argument("--date", help="review a UTC date (YYYY-MM-DD); defaults to today")
    review.add_argument("--json", action="store_true", help="emit machine-readable summary")
    review.set_defaults(handler=run_review)

    gaps = subparsers.add_parser("gaps", help="list scheduled minutes with no successful scan")
    gaps.add_argument("--desk", default=str(DEFAULT_DESK), help="desk JSON path")
    gaps.add_argument("--state", default=str(DEFAULT_STATE), help="local Keystone state directory")
    gaps.add_argument("--as-of", help="judge the cadence at this timestamp; defaults to now")
    gaps.add_argument("--json", action="store_true", help="emit machine-readable summary")
    gaps.set_defaults(handler=run_gaps)

    cron = subparsers.add_parser("cron", help="print a cron line using the desk's configured cadence")
    cron.add_argument("--desk", default=str(DEFAULT_DESK), help="desk JSON path")
    cron.add_argument("--state", default=str(DEFAULT_STATE), help="local Keystone state directory")
    cron.add_argument("--binary", help="Keystone executable; defaults to build/keystone or PATH")
    cron.add_argument("--wrapper", help="research wrapper path")
    cron.set_defaults(handler=run_cron)
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return int(args.handler(args))
    except (OSError, ValueError) as exc:
        print(str(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
