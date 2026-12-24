"""Session capability checks in headless Chrome."""

import time

from .cdp import CDPClient
from .web_harness import Diagnostics


_NO_WEBRTC_TITLE = "This browser cannot show the remote desktop. Try another browser."


def _run_missing_webrtc_case(ws_url: str, url: str, offer_requests: list, stub_js: str, label: str) -> None:
    cdp = CDPClient(ws_url, timeout=15, handshake_timeout=15)
    target = cdp.call("Target.createTarget", {"url": "about:blank"})["targetId"]
    session = cdp.call("Target.attachToTarget", {"targetId": target, "flatten": True})["sessionId"]
    diag = Diagnostics()
    cdp.on_event(diag.handle_event)
    try:
        cdp.call("Page.enable", session_id=session)
        cdp.call("Runtime.enable", session_id=session)
        cdp.call("Network.enable", session_id=session)
        cdp.call("Page.addScriptToEvaluateOnNewDocument", {
            "source": f"window.__origRTCPeerConnection = window.RTCPeerConnection;\n{stub_js}\n",
        }, session_id=session)

        offers_before = len(offer_requests)
        cdp.call("Page.navigate", {"url": url}, session_id=session)

        def snapshot():
            return cdp.evaluate(
                """(() => {
                  const overlay = document.getElementById('connection');
                  const title = document.getElementById('connectionTitle');
                  const reconnect = document.getElementById('reconnect');
                  const copyBtn = document.getElementById('copyForAI');
                  if (!overlay || !title || !reconnect || !copyBtn) return null;
                  return {
                    overlayHidden: overlay.hidden,
                    title: (title.textContent || '').trim(),
                    reconnectHidden: reconnect.hidden,
                    copyHidden: copyBtn.hidden,
                    observedTitles: window.__observedTitles || [],
                  };
                })()""",
                session,
            )

        deadline = time.monotonic() + 10.0
        state = None
        while time.monotonic() < deadline:
            state = snapshot()
            if state and not state["overlayHidden"] and state["title"] == _NO_WEBRTC_TITLE:
                break
            time.sleep(0.05)

        if not state or state["overlayHidden"] or state["title"] != _NO_WEBRTC_TITLE:
            raise RuntimeError(f"[{label}] Missing WebRTC overlay did not settle: {state!r}")
        if state["reconnectHidden"] or state["copyHidden"]:
            raise RuntimeError(f"[{label}] Expected reconnect and Copy for AI visible: {state!r}")
        if len(offer_requests) != offers_before:
            raise RuntimeError(f"[{label}] Unexpected /api/offer request when WebRTC unavailable")

        # Start observing title mutations once settled: backoff, foreground, online, and manual reconnect
        # must never flash "Connecting" while WebRTC remains unavailable.
        cdp.evaluate(
            """(() => {
              window.__observedTitles = [];
              const el = document.getElementById('connectionTitle');
              const record = () => { const s = (el.textContent || '').trim(); if (s) window.__observedTitles.push(s); };
              new MutationObserver(record).observe(el, { childList: true, characterData: true, subtree: true });
            })()""",
            session,
        )

        # Wait past initial retry delays and trigger visibilitychange + online + manual Reconnect.
        time.sleep(0.75)
        cdp.evaluate(
            """(() => {
              document.dispatchEvent(new Event('visibilitychange'));
              window.dispatchEvent(new Event('online'));
            })()""",
            session,
        )
        time.sleep(0.35)
        cdp.evaluate("document.getElementById('reconnect').click()", session)
        time.sleep(0.35)

        after = snapshot()
        if not after or after["overlayHidden"] or after["title"] != _NO_WEBRTC_TITLE:
            raise RuntimeError(f"[{label}] Missing WebRTC state regressed after recovery events: {after!r}")
        if after["reconnectHidden"] or after["copyHidden"]:
            raise RuntimeError(f"[{label}] Expected reconnect and Copy for AI still visible: {after!r}")
        if any("Connecting" in title for title in after["observedTitles"]):
            raise RuntimeError(f"[{label}] Saw Connecting after recovery/reconnect: {after['observedTitles']!r}")
        if len(offer_requests) != offers_before:
            raise RuntimeError(f"[{label}] Unexpected /api/offer after recovery/reconnect")

        # Restoring RTCPeerConnection and clicking Reconnect must recover normally.
        cdp.evaluate(
            """(() => {
              window.RTCPeerConnection = window.__origRTCPeerConnection;
              document.getElementById('reconnect').click();
            })()""",
            session,
        )
        recover_deadline = time.monotonic() + 10.0
        while time.monotonic() < recover_deadline and len(offer_requests) == offers_before:
            time.sleep(0.05)
        if len(offer_requests) == offers_before:
            raise RuntimeError(f"[{label}] Manual reconnect did not recover after restoring RTCPeerConnection")

        with diag.lock:
            errors = (
                [f"console.error: {e}" for e in diag.console_errors]
                + [f"pageerror: {e}" for e in diag.page_errors]
                + [f"http: {e}" for e in diag.http_errors]
            )
        if errors:
            raise RuntimeError(f"[{label}] Unexpected browser errors: {errors!r}")
    finally:
        try:
            cdp.call("Target.closeTarget", {"targetId": target})
        except Exception:
            pass
        cdp.close()


def run_missing_webrtc_check(ws_url: str, url: str, offer_requests: list) -> None:
    _run_missing_webrtc_case(ws_url, url, offer_requests, "delete window.RTCPeerConnection;", "deleted")
    _run_missing_webrtc_case(ws_url, url, offer_requests, "window.RTCPeerConnection = {};", "non-callable")
