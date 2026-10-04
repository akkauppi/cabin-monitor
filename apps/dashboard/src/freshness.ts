import type { Observation } from '../../../packages/contracts/index';

/** Web delivery includes the collector's upload interval and browser polling.
 * Receipt/contact never substitutes for the actual measurement timestamp. */
export function freshness(
  record: Observation | null,
  now: number,
  interval: number,
) {
  if (
    !record ||
    record.last_measurement_at === null ||
    record.clock_quality === 'unknown'
  )
    return 'Ei tietoa';
  const age = now - record.last_measurement_at;
  if (age < -5) return 'Kello edellä';
  if (age > Math.max(300, 2 * interval + 60)) return 'Vanhentunut';
  if (age > interval + 120) return 'Odottaa päivitystä';
  return 'Tuore';
}
