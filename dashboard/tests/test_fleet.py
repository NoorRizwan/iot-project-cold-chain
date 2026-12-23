from app.main import Fleet


def tel(dev, ts, temp, **kw):
    return {"device": dev, "ts": ts, "temp_c": temp, "state": "NORMAL", **kw}


def test_telemetry_updates_state_and_history():
    f = Fleet()
    out = f.apply("coldchain/v1/van-03/telemetry", tel("van-03", 1000, 5.0))
    assert out["type"] == "van" and out["van"]["temp_c"] == 5.0
    assert f.snapshot()["history"]["van-03"] == [[1000, 5.0]]


def test_buffered_replay_does_not_overwrite_newer_live_state():
    f = Fleet()
    f.apply("coldchain/v1/van-03/telemetry", tel("van-03", 2000, 6.0))
    assert f.apply("coldchain/v1/van-03/telemetry", tel("van-03", 1000, 9.9, buffered=True)) is None
    assert f.vans["van-03"]["temp_c"] == 6.0


def test_lwt_marks_offline():
    f = Fleet()
    f.apply("coldchain/v1/van-04/status", {"online": False, "reason": "lwt"})
    assert f.vans["van-04"]["online"] is False


def test_alert_and_notification_go_to_event_feed():
    f = Fleet()
    f.apply("coldchain/v1/van-05/alert", {"device": "van-05", "from": "NORMAL", "to": "BREACH", "reason": "EXCURSION"})
    f.apply("coldchain/ops/notifications", {"kind": "ESCALATED", "tier": 2, "message": "x"})
    kinds = [e["type"] for e in f.snapshot()["events"]]
    assert kinds == ["notification", "alert"]


def test_malformed_topic_ignored():
    assert Fleet().apply("coldchain/v1", {}) is None
