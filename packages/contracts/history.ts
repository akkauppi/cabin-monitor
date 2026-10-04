export type HistoryPoint = {
  at: number;
  until: number;
  temperature: number | null;
  temperature_min: number | null;
  temperature_max: number | null;
  humidity: number | null;
  humidity_min: number | null;
  humidity_max: number | null;
  samples: number;
  // Bounds of source windows containing this metric, available for detail.
  // These are collection windows, not timestamps of every individual sample.
  temperature_window_start?: number | null;
  temperature_window_end?: number | null;
  humidity_window_start?: number | null;
  humidity_window_end?: number | null;
  // Last recorded observation containing the metric, independent of bucket key.
  temperature_observed_at?: number | null;
  humidity_observed_at?: number | null;
};
export type History = {
  sensor: { id: number; name: string };
  from: number;
  to: number;
  bucket_seconds: number;
  resolution: 'detail' | 'hour' | 'day';
  first_available_at: number | null;
  points: HistoryPoint[];
};
