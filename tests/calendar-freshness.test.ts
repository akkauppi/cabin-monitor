import { test } from 'node:test';
import assert from 'node:assert/strict';
import { calendarDay } from '../packages/backend/calendar';
import { freshness } from '../apps/dashboard/src/freshness';
import { observationSchema } from '../packages/contracts/index';
import fixture from '../packages/contracts/fixtures/ingest-v1.json' with { type: 'json' };

const timestamp = (iso: string) => Date.parse(iso) / 1000;
test('Finnish days use local midnight and retain spring/autumn DST hours', () => {
  for (const [at, start, end] of [
    ['2026-01-05T12:00:00Z', '2026-01-04T22:00:00Z', '2026-01-05T22:00:00Z'],
    ['2026-03-29T12:00:00Z', '2026-03-28T22:00:00Z', '2026-03-29T21:00:00Z'],
    ['2026-10-25T12:00:00Z', '2026-10-24T21:00:00Z', '2026-10-25T22:00:00Z'],
    ['2026-10-03T22:00:00Z', '2026-10-03T21:00:00Z', '2026-10-04T21:00:00Z'],
  ]) {
    const day = calendarDay(timestamp(at), 'Europe/Helsinki');
    assert.equal(day.start, timestamp(start));
    assert.equal(day.end, timestamp(end));
    assert.deepEqual(calendarDay(day.start, 'Europe/Helsinki'), day);
    assert.deepEqual(calendarDay(day.end - 1, 'Europe/Helsinki'), day);
    assert.equal(calendarDay(day.end, 'Europe/Helsinki').start, day.end);
  }
});
test('browser freshness accounts for cadence, but cannot be refreshed by receipt or unknown time', () => {
  const r = observationSchema.parse(fixture.records[0]);
  const at = r.last_measurement_at!;
  assert.equal(freshness(r, at + 360, 300), 'Tuore');
  assert.equal(freshness(r, at + 421, 300), 'Odottaa päivitystä');
  assert.equal(freshness(r, at + 660, 300), 'Odottaa päivitystä');
  assert.equal(freshness(r, at + 661, 300), 'Vanhentunut');
  assert.equal(freshness(r, at + 301, 60), 'Vanhentunut');
  assert.equal(freshness(r, at - 10, 300), 'Kello edellä');
  assert.equal(
    freshness({ ...r, clock_quality: 'unknown' }, at, 300),
    'Ei tietoa',
  );
  assert.equal(
    freshness({ ...r, last_measurement_at: null }, at, 300),
    'Ei tietoa',
  );
  assert.equal(freshness(null, at, 300), 'Ei tietoa');
});
