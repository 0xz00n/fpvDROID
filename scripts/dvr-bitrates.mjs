// Reproduce the DVR suggestions offline with Node 22.13+ and the SQLite file linked in
// docs/development.md. Only the resulting bitrate table ships in the app.
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';

const file = process.argv[2];
if (!file) throw Error('Usage: node scripts/dvr-bitrates.mjs path/to/media3_codecdb_database.sqlite');
const sha = createHash('sha256').update(readFileSync(file)).digest('hex');
if (sha !== 'be69eb42e332dcc0c6c5989efdb1bd4e206e3bc7b3c7ca403efe525145439b40') {
  throw Error('Expected the documented AndroidX CodecDB revision');
}
const db = new DatabaseSync(file, { readOnly: true });
const feeds = [[768, 576, 50], [1024, 576, 50], [646, 484, 60], [640, 480, 60], [860, 484, 60], [864, 480, 60],
               [960, 720, 60], [720, 536, 60], [720, 536, 90], [1440, 1080, 30]];

// Select measured chipset curves for SDR AVC High / HEVC Main, one-second keyframes,
// no B-frames and no vendor tuning. Ignore fallback aliases of chipsets already counted.
// FramePixels is CodecDB's historical column name for *pixels per second*.
const query = db.prepare(`
  SELECT CAST(c.ChipsetId AS TEXT) AS chip, p.FramePixels AS pixels,
         p.CoefficientA AS a, p.CoefficientB AS b, p.MinBitrateKbps AS floor
  FROM Codec c JOIN VideoEncoderQualityModelParameters p USING (CodecId)
  JOIN VideoEncoderSettings s USING (VideoEncoderSettingsId)
  WHERE c.Mime = ? AND s.Profile = ? AND c.TierId IS NOT NULL AND c.ChipsetId IS NOT NULL
    AND s.MaxBFrames = 0 AND s.KeyFrameInterval = 1 AND NOT EXISTS (
      SELECT 1 FROM VideoEncoderSettingsExtension e
      WHERE e.VideoEncoderSettingsId = s.VideoEncoderSettingsId)
  ORDER BY c.ChipsetId, p.FramePixels`);

function median(values) {
  const sorted = values.toSorted((a, b) => a - b);
  return (sorted[Math.floor((sorted.length - 1) / 2)] + sorted[Math.floor(sorted.length / 2)]) / 2;
}

for (const [mime, profile] of [['video/hevc', 1], ['video/avc', 8]]) {
  const models = Object.groupBy(query.all(mime, profile), row => row.chip);
  for (const [w, h, fps] of feeds) {
    const pixels = w * h * fps;
    const estimates = [76, 88, 94].map(quality => {
      const rates = Object.values(models).map(rows => {
        const lo = rows.findLast(row => row.pixels <= pixels);
        const hi = rows.find(row => row.pixels >= pixels);
        if (!lo || !hi || new Set(rows.map(r => r.pixels)).size !== rows.length) {
          throw Error('Expected one measured curve per chipset bracketing this pixel rate');
        }
        const weight = hi === lo ? 0 : (pixels - lo.pixels) / (hi.pixels - lo.pixels);
        const interpolate = key => lo[key] + weight * (hi[key] - lo[key]);
        // Media3's PCI rate-distortion model predicts kb/s from the target VMAF.
        return Math.max(interpolate('floor'), interpolate('a') / (quality - interpolate('b')));
      });
      if (!rates.length || !rates.every(rate => Number.isFinite(rate) && rate > 0)) throw Error('Invalid model');
      return Math.round(median(rates) / 1000);
    });
    console.log(mime, w, h, fps, ...estimates, '(' + Object.keys(models).length + ' chipsets; Mb/s)');
  }
}
db.close();
