export const value = (number: number | null | undefined, digits = 1) =>
  number == null
    ? '—'
    : new Intl.NumberFormat('fi-FI', {
        minimumFractionDigits: digits,
        maximumFractionDigits: digits,
        useGrouping: false,
      }).format(number);
export const dateTime = (seconds: number, timezone = 'Europe/Helsinki') =>
  new Intl.DateTimeFormat('fi-FI', {
    timeZone: timezone,
    dateStyle: 'short',
    timeStyle: 'short',
  }).format(seconds * 1000);
export const clockQuality: Record<string, string> = {
  synchronized: 'Synkronoitu',
  rtc: 'Laitteen kello',
  reconstructed: 'Palautettu',
  unknown: 'Tuntematon',
};

export class UiError extends Error {}
