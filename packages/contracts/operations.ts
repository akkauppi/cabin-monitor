import { z } from 'zod';
import { gatewayIdSchema } from './index';

export const digestSchema = z.string().regex(/^[a-f0-9]{64}$/);
const counter = z.number().int().nonnegative().max(Number.MAX_SAFE_INTEGER);
export const healthSchema = z
  .object({
    schema_version: z.literal(1),
    gateway_id: gatewayIdSchema,
    firmware_version: z.string().regex(/^[A-Za-z0-9._-]{1,31}$/),
    elf_sha256: digestSchema,
    boot_id: z.string().regex(/^[a-f0-9]{32}$/),
    uptime_ms: counter,
    queue_depth: counter,
    queue_capacity: counter,
    oldest_queued_at: z.number().int().nonnegative().nullable(),
    reset_reason: counter,
    clock_quality: z.enum(['unknown', 'synchronized', 'rtc', 'reconstructed']),
    ble_scanning: z.boolean(),
    display_ready: z.boolean(),
    storage_ready: z.boolean(),
    storage_status: z.number().int().min(-5).max(1),
    data_loss_count: counter,
    quarantined_records: counter,
    free_internal_heap_bytes: counter,
    minimum_free_internal_heap_bytes: counter,
    largest_internal_block_bytes: counter,
    ota_request_id: z.string().regex(/^(?:[a-f0-9]{32})?$/),
    ota_status: z.enum([
      'idle',
      'downloading',
      'booting',
      'confirmed',
      'failed',
    ]),
    ota_detail: z.string().regex(/^[a-z0-9_]{0,48}$/),
  })
  .strict();
export type GatewayHealth = z.infer<typeof healthSchema>;
export const alertSettingsSchema = z
  .object({
    bridge_minutes: z.number().int().min(10).max(120),
    sensor_minutes: z.number().int().min(15).max(240),
  })
  .strict();
export type FirmwareRelease = {
  version: string;
  sha256: string;
  elf_sha256: string;
  size: number;
  board: 'waveshare-esp32s3-rlcd-4.2';
};
