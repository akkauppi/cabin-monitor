import { z } from 'zod';

export const discoveryCandidateSchema = z
  .object({
    sensor_id: z.string().regex(/^[A-F0-9]{12}$/),
    temperature_c: z.number().finite().min(-200).max(200).nullable(),
    humidity_pct: z.number().finite().min(0).max(100).nullable(),
    rssi_dbm: z.number().int().min(-127).max(20),
    last_packet_age_ms: z.number().int().min(0).max(300_000),
  })
  .strict();
const candidates = z
  .array(discoveryCandidateSchema)
  .max(16)
  .refine(
    (values) =>
      new Set(values.map((value) => value.sensor_id)).size === values.length,
  );
export const discoveryReportSchema = z
  .object({
    schema_version: z.literal(1),
    request_id: z
      .string()
      .regex(/^[a-f0-9]{32}$/)
      .nullable(),
    finished: z.boolean(),
    candidates,
  })
  .strict()
  .refine(
    (value) =>
      value.request_id !== null ||
      (!value.finished && value.candidates.length === 0),
  );
export const discoveryStateSchema = z
  .object({
    request_id: z
      .string()
      .regex(/^[a-f0-9]{32}$/)
      .nullable(),
    status: z.enum(['idle', 'waiting', 'scanning', 'complete']),
    expires_at: z.number().int().nullable(),
    reported_at: z.number().int().nullable(),
    candidates,
  })
  .strict();
export type DiscoveryCandidate = z.infer<typeof discoveryCandidateSchema>;
export type DiscoveryState = z.infer<typeof discoveryStateSchema>;
