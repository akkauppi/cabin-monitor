import { z } from 'zod';

export const LIMITS = {
  bodyBytes: 65_536,
  records: 20,
  sensors: 5,
  replayDays: 90,
  futureSeconds: 300,
} as const;
export const gatewayIdSchema = z.string().regex(/^[a-zA-Z0-9_-]{1,64}$/);
export const deviceTokenSchema = z.string().regex(/^[A-Za-z0-9_-]{43}$/);
export const enrollmentSchema = z
  .object({
    schema_version: z.literal(1),
    enrollment_token: deviceTokenSchema,
    device_token: deviceTokenSchema,
    redemption_id: z.string().regex(/^[a-f0-9]{32}$/),
  })
  .strict()
  .refine((r) => r.enrollment_token !== r.device_token, {
    message: 'Generate an independent device token before redemption',
  });
export const sensorConfigurationSchema = z
  .object({
    sensor_id: z.string().regex(/^[A-F0-9]{12}$/),
    name: z
      .string()
      .min(1)
      .max(24)
      .regex(/^[\x20-\x7eÄÖÅäöå]+$/),
    display_order: z.number().int().min(0).max(99),
    low_temperature_c: z.number().finite().min(-80).max(100).nullable(),
    high_temperature_c: z.number().finite().min(-80).max(100).nullable(),
    high_humidity_pct: z.number().finite().min(0).max(100).nullable(),
  })
  .strict()
  .refine(
    (r) =>
      r.low_temperature_c === null ||
      r.high_temperature_c === null ||
      r.low_temperature_c < r.high_temperature_c,
    {
      message: 'Low warning threshold must be below high warning threshold',
    },
  );
const configurationFields = {
  measurement_interval_seconds: z.union([z.literal(60), z.literal(300)]),
  upload_interval_seconds: z.union([z.literal(60), z.literal(300)]),
  sensors: z.array(sensorConfigurationSchema).max(LIMITS.sensors),
};
function validateConfiguration(
  r: {
    measurement_interval_seconds: number;
    upload_interval_seconds: number;
    sensors: { sensor_id: string }[];
  },
  ctx: z.RefinementCtx,
) {
  if (r.measurement_interval_seconds !== r.upload_interval_seconds)
    ctx.addIssue({
      code: 'custom',
      message: 'Measurement and upload profiles must match',
    });
  if (new Set(r.sensors.map((s) => s.sensor_id)).size !== r.sensors.length)
    ctx.addIssue({
      code: 'custom',
      message: 'Sensor identities must be distinct',
    });
}
export const gatewayConfigurationSchema = z
  .object({
    schema_version: z.literal(1),
    version: z.number().int().min(1).max(2_147_483_647),
    gateway_id: gatewayIdSchema,
    site_id: gatewayIdSchema,
    stale_after_seconds: z.literal(300),
    ...configurationFields,
  })
  .strict()
  .superRefine(validateConfiguration);
export const configurationUpdateSchema = z
  .object({
    expected_version: z.number().int().min(1).max(2_147_483_646),
    ...configurationFields,
  })
  .strict()
  .superRefine(validateConfiguration);
export type GatewayConfiguration = z.infer<typeof gatewayConfigurationSchema>;
const id = z.string().regex(/^[a-f0-9]{32}$/);
const time = z.number().int().nonnegative().nullable();
const value = z.number().finite().nullable();
export const statisticSchema = z
  .object({
    count: z.number().int().min(0).max(100_000),
    sum: z.number().finite(),
    min: value,
    max: value,
  })
  .strict()
  .superRefine((s, ctx) => {
    if (
      s.count === 0
        ? s.sum !== 0 || s.min !== null || s.max !== null
        : s.min === null ||
          s.max === null ||
          s.min > s.max ||
          s.sum < s.min * s.count - 0.001 ||
          s.sum > s.max * s.count + 0.001
    )
      ctx.addIssue({
        code: 'custom',
        message: 'Invalid aggregate bounds/count',
      });
  });
export const observationSchema = z
  .object({
    record_id: id,
    sensor_id: z.string().regex(/^[A-F0-9]{12}$/),
    boot_id: id,
    clock_quality: z.enum(['synchronized', 'rtc', 'reconstructed', 'unknown']),
    window_start: time,
    window_end: time,
    last_measurement_at: time,
    last_packet_at: time,
    monotonic_start_ms: z.number().int().nonnegative(),
    monotonic_end_ms: z.number().int().nonnegative(),
    measurement_count: z.number().int().min(0).max(100_000),
    latest: z
      .object({
        temperature_c: value,
        humidity_pct: value,
        pressure_pa: value,
        battery_mv: value,
        tx_power_dbm: value,
        rssi_dbm: value,
        sequence: z.number().int().min(0).max(65_534).nullable(),
      })
      .strict(),
    temperature: statisticSchema,
    humidity: statisticSchema,
    quality_flags: z.number().int().min(0).max(65_535),
  })
  .strict()
  .superRefine((r, ctx) => {
    const fail = (message: string) => ctx.addIssue({ code: 'custom', message });
    if (
      r.monotonic_end_ms < r.monotonic_start_ms ||
      r.monotonic_end_ms - r.monotonic_start_ms > 300_000
    )
      fail('Window must be ordered and at most five minutes');
    if (r.clock_quality === 'unknown') {
      if (
        [
          r.window_start,
          r.window_end,
          r.last_measurement_at,
          r.last_packet_at,
        ].some((t) => t !== null)
      )
        fail('Unknown clock requires null wall times');
    } else {
      if (
        r.window_start === null ||
        r.window_end === null ||
        r.window_start > r.window_end ||
        r.window_end - r.window_start > 300
      )
        fail('Known clock requires ordered window');
      if (
        r.last_measurement_at !== null &&
        (r.last_measurement_at < r.window_start! ||
          r.last_measurement_at > r.window_end!)
      )
        fail('Measurement outside window');
      if (
        r.last_packet_at !== null &&
        (r.last_packet_at < r.window_start! || r.last_packet_at > r.window_end!)
      )
        fail('Packet outside window');
      if (r.measurement_count > 0 && r.last_measurement_at === null)
        fail('New measurement requires reception time');
    }
    if (
      r.temperature.count > r.measurement_count ||
      r.humidity.count > r.measurement_count
    )
      fail('Field count exceeds measurement count');
    for (const [latest, stats] of [
      [r.latest.temperature_c, r.temperature],
      [r.latest.humidity_pct, r.humidity],
    ] as const) {
      if (
        latest !== null &&
        (stats.count === 0 ||
          stats.min === null ||
          stats.max === null ||
          latest < stats.min ||
          latest > stats.max)
      )
        fail('Latest value must occur within its aggregate bounds');
    }
    if (
      r.last_measurement_at !== null &&
      (r.last_packet_at === null || r.last_packet_at < r.last_measurement_at)
    )
      fail('Latest packet cannot precede latest measurement');
    if (
      r.measurement_count === 0 &&
      (r.last_measurement_at !== null ||
        Object.values(r.latest).some((v) => v !== null))
    )
      fail('Empty window must not carry old values');
    if (
      r.measurement_count > 0 &&
      r.latest.temperature_c === null &&
      r.latest.humidity_pct === null
    )
      fail('A valid measurement requires available temperature or humidity');
    if (r.latest.temperature_c === null && !(r.quality_flags & 1))
      fail('Missing temperature needs quality flag');
    if (r.latest.humidity_pct === null && !(r.quality_flags & 2))
      fail('Missing humidity needs quality flag');
    if (r.latest.pressure_pa === null && !(r.quality_flags & 4))
      fail('Missing pressure needs quality flag');
    if (r.latest.battery_mv === null && !(r.quality_flags & 8))
      fail('Missing battery needs quality flag');
    if (
      r.latest.humidity_pct !== null &&
      (r.latest.humidity_pct < 0 || r.latest.humidity_pct > 100) &&
      !(r.quality_flags & 16)
    )
      fail('Questionable humidity requires flag');
  });

// Records are validated separately to permit bounded partial acceptance.
export const envelopeSchema = z
  .object({
    schema_version: z.literal(1),
    gateway_id: z.string().regex(/^[a-zA-Z0-9_-]{1,64}$/),
    firmware_version: z.string().min(1).max(64),
    boot_id: id,
    uptime_ms: z.number().int().nonnegative(),
    queue_depth: z.number().int().nonnegative().max(1_000_000),
    oldest_queued_at: time,
    records: z.array(z.unknown()).max(LIMITS.records),
  })
  .strict();
export type Observation = z.infer<typeof observationSchema>;
export type IngestEnvelope = z.infer<typeof envelopeSchema>;
export type RejectionCode =
  | 'invalid_record'
  | 'sensor_not_registered'
  | 'record_conflict'
  | 'expired_record'
  | 'future_record'
  | 'storage_unavailable'
  | 'quota_exhausted';
export interface IngestResponse {
  schema_version: 1;
  acknowledged: string[];
  rejected: {
    record_id: string | null;
    code: RejectionCode;
    retryable: boolean;
  }[];
  server_time: number;
}

export function stableJson(value: unknown): string {
  if (Array.isArray(value)) return '[' + value.map(stableJson).join(',') + ']';
  if (value !== null && typeof value === 'object')
    return (
      '{' +
      Object.keys(value)
        .sort()
        .map(
          (key) =>
            JSON.stringify(key) +
            ':' +
            stableJson((value as Record<string, unknown>)[key]),
        )
        .join(',') +
      '}'
    );
  return JSON.stringify(value);
}
