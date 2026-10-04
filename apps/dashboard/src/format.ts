export const value = (number: number | null | undefined, digits = 1) =>
  number == null
    ? '—'
    : new Intl.NumberFormat('fi-FI', {
        minimumFractionDigits: digits,
        maximumFractionDigits: digits,
        useGrouping: false,
      }).format(number);
export const dateTime = (
  seconds: number,
  timezone = 'Europe/Helsinki',
  withSeconds = false,
) =>
  new Intl.DateTimeFormat('fi-FI', {
    timeZone: timezone,
    day: 'numeric',
    month: 'numeric',
    year: 'numeric',
    hour: '2-digit',
    minute: '2-digit',
    ...(withSeconds ? { second: '2-digit' as const } : {}),
    timeZoneName: 'shortOffset',
  }).format(seconds * 1000);
export const clockQuality: Record<string, string> = {
  synchronized: 'Synkronoitu',
  rtc: 'Laitteen kello',
  reconstructed: 'Palautettu',
  unknown: 'Tuntematon',
};

export class UiError extends Error {}
