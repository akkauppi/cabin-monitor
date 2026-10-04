export type StorageStatus = {
  policy: {
    detail_days: number;
    hourly_years: number;
    daily_years: number;
    hourly_days: number;
    daily_days: number;
  };
  preview_days: number;
  detail_before: number;
  last_run_at: number | null;
  database_bytes: number | null;
  database_limit_bytes: number;
  detail_rows: number;
  hourly_rows: number;
  daily_rows: number;
  removable_details: number;
  removable_payload_bytes: number;
  protected_current: number;
  blocked_details: number;
};
