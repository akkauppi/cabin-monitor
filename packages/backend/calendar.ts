/** Calendar-day bounds in the site's time zone, including 23/25-hour days.
 * Searching UTC instants also handles zones whose clocks change at midnight. */
export function calendarDay(at: number, timezone: string) {
  const format = new Intl.DateTimeFormat('en-CA', {
    timeZone: timezone,
    year: 'numeric',
    month: '2-digit',
    day: '2-digit',
  });
  const date = (time: number) => {
    const parts = format.formatToParts(time * 1000);
    const get = (type: string) => parts.find((p) => p.type === type)!.value;
    return `${get('year')}-${get('month')}-${get('day')}`;
  };
  const label = date(at);
  const boundary = (low: number, high: number, after: boolean) => {
    while (low < high) {
      const middle = Math.floor((low + high) / 2);
      if (after ? date(middle) <= label : date(middle) < label)
        low = middle + 1;
      else high = middle;
    }
    return low;
  };
  return {
    start: boundary(at - 172800, at, false),
    end: boundary(at, at + 172800, true),
    timezone,
  };
}
