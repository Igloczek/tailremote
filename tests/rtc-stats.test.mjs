import test from 'node:test';
import assert from 'node:assert/strict';

globalThis.window ??= { addEventListener() {}, removeEventListener() {} };
globalThis.document ??= {
  documentElement: { lang: 'en' },
  getElementById: () => null,
  addEventListener() {},
  removeEventListener() {},
};
globalThis.localStorage ??= { getItem: () => null, setItem() {}, removeItem() {} };
globalThis.sessionStorage ??= { getItem: () => null, setItem() {}, removeItem() {} };

const { applyViewerAnswer, summarizeRtcStats, readInboundVideoDiag } = await import('../web/session.js');
const { resolveHostCaptureCause } = await import('../web/overlay.js');

test('summarizeRtcStats formats succeeded pair and redacts IP addresses and ports', () => {
  const report = new Map([
    ['in-v', { type: 'inbound-rtp', kind: 'video', bytesReceived: 452100, framesDecoded: 120 }],
    ['tr', { type: 'transport', selectedCandidatePairId: 'cp1' }],
    ['cp1', { type: 'candidate-pair', state: 'succeeded', nominated: true, localCandidateId: 'lc1', remoteCandidateId: 'rc1' }],
    ['lc1', { type: 'local-candidate', candidateType: 'host', protocol: 'udp', address: '100.64.0.2', port: 51234 }],
    ['rc1', { type: 'remote-candidate', candidateType: 'host', protocol: 'udp', address: '100.64.0.1', port: 49152 }],
  ]);
  const out = summarizeRtcStats(report);
  assert.equal(out, 'rxBytes=452100, decFrames=120, pair=succeeded(host->host,udp), local=host/udp, remote=host/udp');
  assert.doesNotMatch(out, /100\.64\.0\./);
  assert.doesNotMatch(out, /51234|49152/);
});

test('summarizeRtcStats surfaces failed ICE pair and deduplicates candidate types', () => {
  const report = new Map([
    ['in-v', { type: 'inbound-rtp', kind: 'video', bytesReceived: 0, framesDecoded: 0 }],
    ['cp1', { type: 'candidate-pair', state: 'failed', localCandidateId: 'lc1', remoteCandidateId: 'rc1' }],
    ['lc1', { type: 'local-candidate', candidateType: 'host', protocol: 'udp' }],
    ['lc2', { type: 'local-candidate', candidateType: 'host', protocol: 'udp' }],
    ['lc3', { type: 'local-candidate', candidateType: 'srflx', protocol: 'udp' }],
    ['rc1', { type: 'remote-candidate', candidateType: 'host', protocol: 'udp' }],
  ]);
  assert.equal(
    summarizeRtcStats(report),
    'rxBytes=0, decFrames=0, pair=failed(host->host,udp), local=host/udp+srflx/udp, remote=host/udp',
  );
});

test('summarizeRtcStats handles empty report without candidates', () => {
  assert.equal(
    summarizeRtcStats(new Map()),
    'rxBytes=0, decFrames=0, pair=none, local=none, remote=none',
  );
  assert.equal(summarizeRtcStats(null), null);
});

test('readInboundVideoDiag reads framesDecoded, framesReceived, packetsReceived, packetsLost, and codec mimeType', async () => {
  const pc = {
    getStats: async () => new Map([
      ['c1', { type: 'codec', mimeType: 'video/H265' }],
      ['in-v', { type: 'inbound-rtp', kind: 'video', codecId: 'c1', framesDecoded: 0, framesReceived: 4, packetsReceived: 64, packetsLost: 2 }],
    ]),
  };
  assert.deepEqual(await readInboundVideoDiag(pc), {
    framesDecoded: 0,
    framesReceived: 4,
    packetsReceived: 64,
    packetsLost: 2,
    codec: 'video/H265',
  });
});

test('resolveHostCaptureCause maps session-locked and ignores unrelated status', () => {
  const cause = resolveHostCaptureCause({
    lastSessionErrorCode: 'session-locked',
    lastSessionError: 'BitBlt desktop (HRESULT 0x80070006)',
  });
  assert.equal(cause?.code, 'session-locked');
  assert.match(cause?.message || '', /locked/i);
  assert.equal(cause?.rawError, 'BitBlt desktop (HRESULT 0x80070006)');
  assert.equal(resolveHostCaptureCause({ lastSessionError: 'BitBlt desktop (HRESULT 0x80070006)' }), null);
  assert.equal(resolveHostCaptureCause(null), null);
});

test('LAN media path overrides only Tailscale status for selected private host pairs', async () => {
  const { selectedLanCandidate, mediaNetworkPath, formatNetworkPath } = await import('../web/panel-stream.js');
  const pair = { remoteCandidateId: 'remote', state: 'succeeded' };
  const remote = { candidateType: 'host' };
  const report = new Map([['remote', remote]]);
  for (const address of ['10.0.0.1', '172.16.0.1', '172.31.255.9', '192.168.3.2']) {
    remote.address = address;
    const lan = selectedLanCandidate(report, pair);
    assert.equal(lan, true);
    assert.equal(formatNetworkPath(mediaNetworkPath('relay:fra', lan)), 'LAN');
    assert.equal(formatNetworkPath(mediaNetworkPath('direct', lan)), 'LAN');
    assert.equal(mediaNetworkPath('', lan), '');
  }
  assert.equal(selectedLanCandidate(report, undefined), false);
  assert.equal(selectedLanCandidate(report, { ...pair, state: 'failed' }), false);
  remote.candidateType = 'relay';
  assert.equal(selectedLanCandidate(report, pair), false);
  remote.candidateType = 'host';
  for (const address of ['172.15.0.1', '172.32.0.1', '192.169.0.1', '100.70.1.1', '10.0.0.256', 'peer.local', '']) {
    remote.address = address;
    assert.equal(selectedLanCandidate(report, pair), false);
  }
  assert.equal(formatNetworkPath(mediaNetworkPath('relay:fra', false)), 'DERP (fra)');
});

test('viewer gives LAN the first check and keeps tunnel-only answers intact', async () => {
  const host = ip => `a=candidate:1 1 udp 100 ${ip} 27490 typ host\r\n`;
  const base = 'm=video 9 UDP/TLS/RTP/SAVPF 96\r\na=ice-options:trickle\r\n';
  const fallback = host('100.125.86.124') + host('fd7a:115c:a1e0::123') + 'a=end-of-candidates\r\n';
  const pc = Object.assign(new EventTarget(), {
    iceConnectionState: 'connected',
    setRemoteDescription({sdp}) { this.sdp = sdp; },
    added: [],
    addIceCandidate(c) { this.added.push(c); },
  });
  await applyViewerAnswer(pc, base + fallback);
  assert.equal(pc.sdp, base + fallback);
  const lan = base + host('192.168.1.10');
  await applyViewerAnswer(pc, lan + fallback);
  assert.equal(pc.sdp, lan);
  assert.deepEqual(pc.added, [null]);
  pc.iceConnectionState = 'checking';
  pc.added = [];
  await applyViewerAnswer(pc, lan + fallback);
  assert.equal(pc.sdp, lan);
  assert.deepEqual(pc.added.map(c => c?.candidate.split(' ')[4]), ['100.125.86.124', 'fd7a:115c:a1e0::123', undefined]);
  assert.equal(pc.added[0].sdpMLineIndex, 0);
});
