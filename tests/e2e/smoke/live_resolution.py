"""Measure Data Saver transitions against a running host and real Chrome video."""
from __future__ import annotations

import argparse
import base64
import json
from pathlib import Path
import tempfile
import time

from .cdp import CDPClient
from .web_harness import find_chrome, launch_chrome

PRELOAD = """(() => {
  const m = window.resizeMetrics = { peers: [], disconnects: 0, blackFrames: 0,
    frames: 0, overlays: 0, sizes: [], channelCloses: 0, streamRequests: [], channels: [], inputSends: 0 };
  const Base = window.RTCPeerConnection;
  window.RTCPeerConnection = class extends Base {
    constructor(...args) {
      super(...args); m.peers.push(this);
      this.addEventListener('connectionstatechange', () => {
        if (m.active && this.connectionState !== 'connected') m.disconnects++;
      });
    }
    createDataChannel(...args) {
      const ch = super.createDataChannel(...args); m.channels.push(ch);
      ch.addEventListener('close', () => { if (m.active) m.channelCloses++; });
      return ch;
    }
  };
  const fetchOriginal = window.fetch;
  window.fetch = async (...args) => {
    const stream = String(args[0]).endsWith('/stream');
    const body = stream ? JSON.parse(args[1].body) : null;
    if (stream && m.legacy) {
      const request = {...body};
      delete request.updateMaxSize; delete request.maxWidth; delete request.maxHeight;
      args[1] = {...args[1], body: JSON.stringify(request)};
    }
    const r = await fetchOriginal(...args);
    if (stream) m.streamRequests.push({body, status: r.status,
      maxSizeApplied: (await r.clone().json()).maxSizeApplied === true});
    return r;
  };
  m.start = (sendInput) => {
    m.active = true;
    let seq = 1000;
    if (sendInput) m.inputTimer = setInterval(() => {
      const ch = m.channels.find(c => c.label === 'mouse' && c.readyState === 'open');
      if (!ch) return;
      const buf = new ArrayBuffer(10), view = new DataView(buf);
      view.setUint8(0, 1); view.setUint16(2, 32768 + (seq % 2), true);
      view.setUint16(4, 32768, true); view.setUint32(6, ++seq, true);
      ch.send(buf); m.inputSends++;
    }, 40);
    const video = document.querySelector('video');
    const canvas = document.createElement('canvas'); canvas.width = 32; canvas.height = 18;
    const ctx = canvas.getContext('2d', {willReadFrequently: true});
    function frame() {
      if (!m.active) return;
      ctx.drawImage(video, 0, 0, 32, 18);
      const pixels = ctx.getImageData(0, 0, 32, 18).data;
      m.pixels = Array.from(pixels);
      if (m.idleReference) m.idleDrift = Math.max(m.idleDrift, m.pixelDifference(m.idleReference));
      let sum = 0; for (let i = 0; i < pixels.length; i += 4)
        sum += pixels[i] + pixels[i+1] + pixels[i+2];
      if (sum < 32 * 18 * 3) m.blackFrames++;
      m.frames++;
      const size = [video.videoWidth, video.videoHeight].join('x');
      if (m.sizes.at(-1) !== size) m.sizes.push(size);
      video.requestVideoFrameCallback(frame);
    }
    function overlay() {
      if (!m.active) return;
      if (document.querySelector('#connection').getBoundingClientRect().width > 0) m.overlays++;
      requestAnimationFrame(overlay);
    }
    video.requestVideoFrameCallback(frame); requestAnimationFrame(overlay);
  };
  m.pixelDifference = (reference) => {
    let sum = 0;
    for (let i = 0; i < reference.length; i++)
      if (i % 4 !== 3) sum += Math.abs(reference[i] - m.pixels[i]);
    return sum / (32 * 18 * 3);
  };
})()"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--url', required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--width', type=int, default=1600)
    parser.add_argument('--height', type=int, default=1000)
    parser.add_argument('--idle', action='store_true')
    parser.add_argument('--idle-still-frames', action='store_true',
                        help='Verify unchanged pixels while the host repeats still frames')
    parser.add_argument('--capture-mode')
    parser.add_argument('--legacy-host', action='store_true')
    args = parser.parse_args()
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='tailremote-resize-chrome-') as tmp:
        proc, ws = launch_chrome(find_chrome(), Path(tmp), extra_flags=[
            '--autoplay-policy=no-user-gesture-required', '--ignore-certificate-errors'])
        cdp = CDPClient(ws)
        try:
            target = next(t for t in cdp.call('Target.getTargets')['targetInfos'] if t['type'] == 'page')
            sid = cdp.call('Target.attachToTarget', {'targetId': target['targetId'], 'flatten': True})['sessionId']
            def ev(source):
                return cdp.evaluate(source, sid)
            def wait(source, timeout=30):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    value = ev(source)
                    if value:
                        return value
                    time.sleep(.1)
                raise RuntimeError(f'Timed out: {source}; state=' + str(ev(
                    "({text:document.body.innerText, peers:resizeMetrics.peers.map(p=>p.connectionState)})")))
            def screenshot(name):
                shot = cdp.call('Page.captureScreenshot', {'format': 'png'}, session_id=sid)
                (output / (name + '.png')).write_bytes(base64.b64decode(shot['data']))
            cdp.call('Page.enable', session_id=sid)
            cdp.call('Runtime.enable', session_id=sid)
            cdp.call('Emulation.setDeviceMetricsOverride', {
                'width': args.width, 'height': args.height, 'deviceScaleFactor': 2, 'mobile': False,
                'screenWidth': args.width, 'screenHeight': args.height}, session_id=sid)
            cdp.call('Page.addScriptToEvaluateOnNewDocument', {'source': PRELOAD}, session_id=sid)
            cdp.call('Page.navigate', {'url': args.url}, session_id=sid)
            wait("resizeMetrics.peers.some(p=>p.connectionState==='connected') && document.querySelector('video').videoWidth > 0")
            time.sleep(1)
            def audio():
                return ev("""(async () => {const stats=await resizeMetrics.peers.at(-1).getStats();
                  const a=[...stats.values()].find(s=>s.type==='inbound-rtp' && s.kind==='audio');
                  const track=resizeMetrics.peers.at(-1).getReceivers().find(r=>r.track?.kind==='audio')?.track;
                  return {id:track?.id, state:track?.readyState, packets:a?.packetsReceived || 0};})()""")
            audio_before = audio()
            before = ev("[document.querySelector('video').videoWidth, document.querySelector('video').videoHeight]")
            ev("resizeMetrics.legacy = " + str(args.legacy_host).lower() + "; resizeMetrics.start(" +
               str(not args.idle).lower() + "); document.querySelector('#qualityButton').click()")
            def settle():
                if args.idle:
                    time.sleep(2)
                    frames = ev("resizeMetrics.frames")
                    ev("resizeMetrics.idleDrift=0; resizeMetrics.idleReference=resizeMetrics.pixels")
                    time.sleep(1)
                    drift = ev("resizeMetrics.idleDrift")
                    ev("resizeMetrics.idleReference=null")
                    assert drift <= 2, f'Desktop did not become idle: pixel drift={drift}'
                    if not args.idle_still_frames:
                        assert ev("resizeMetrics.frames") == frames, 'Desktop did not become idle'
                    if args.capture_mode:
                        mode = ev("(async()=>{const s=await (await fetch('/api/status')).json();return s.sessions[0].capture})()")
                        assert mode == args.capture_mode, mode
            settle()
            ev("resizeMetrics.beforePixels=resizeMetrics.pixels")
            screenshot('auto-before')
            started = time.monotonic()
            ev("Array.from(document.querySelectorAll('.segmented button')).find(b=>/Data Saver/i.test(b.textContent)).click()")
            wait("resizeMetrics.streamRequests.length===1 && document.querySelector('video').videoWidth < " + str(before[0]),
                 timeout=2 if args.idle else 30)
            saver_delay = time.monotonic() - started
            time.sleep(1)
            saver = ev("[document.querySelector('video').videoWidth, document.querySelector('video').videoHeight]")
            saver_drift = ev("resizeMetrics.pixelDifference(resizeMetrics.beforePixels)")
            screenshot('data-saver')
            audio_saver = audio()
            settle()
            started = time.monotonic()
            ev("document.querySelector('.segmented button').click()")
            wait("resizeMetrics.streamRequests.length===2 && document.querySelector('video').videoWidth === " + str(before[0]),
                 timeout=2 if args.idle else 30)
            auto_delay = time.monotonic() - started
            time.sleep(1)
            auto_drift = ev("resizeMetrics.pixelDifference(resizeMetrics.beforePixels)")
            screenshot('auto-after')
            result = ev("""(() => { const m=resizeMetrics; m.active=false; clearInterval(m.inputTimer);
              return {peers:m.peers.length, disconnects:m.disconnects, blackFrames:m.blackFrames,
              frames:m.frames, overlays:m.overlays, sizes:m.sizes, channelCloses:m.channelCloses,
              inputSends:m.inputSends, streamRequests:m.streamRequests, state:m.peers.at(-1).connectionState}; })()""")
            result.update(before=before, saver=saver, audio=[audio_before, audio_saver, audio()],
                          resizeSeconds=[saver_delay, auto_delay], idle=args.idle, legacyHost=args.legacy_host,
                          pixelDrift=[saver_drift, auto_drift], captureMode=args.capture_mode)
            (output / 'metrics.json').write_text(json.dumps(result, indent=2))
            print(json.dumps(result))
            assert result['peers'] == (3 if args.legacy_host else 1) and result['state'] == 'connected', result
            assert result['frames'] > 0, result
            if not args.legacy_host:
                assert result['blackFrames'] == 0, result
                assert all(result[k] == 0 for k in
                    ('disconnects', 'overlays', 'channelCloses')), result
                assert len({a['id'] for a in result['audio']}) == 1 and all(a['state'] == 'live' for a in result['audio']), result
                assert all(result['audio'][i]['packets'] > result['audio'][i-1]['packets'] for i in (1, 2)), result
            assert (result['inputSends'] == 0) if args.idle else (result['inputSends'] > 0), result
            if args.idle:
                assert max(result['pixelDrift']) <= 6, result
                assert result['sizes'] == ['x'.join(map(str, size)) for size in (before, saver, before)], result
            assert saver[0] <= 1920 and saver[1] <= 1080, result
            assert all(r['status'] == 200 and r['body']['updateMaxSize'] and
                       r['maxSizeApplied'] == (not args.legacy_host) for r in result['streamRequests']), result
        finally:
            cdp.close()
            proc.terminate()
            proc.wait(timeout=10)


if __name__ == '__main__':
    main()
