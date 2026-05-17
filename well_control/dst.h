
struct DateTimeUTC {
  int year;   // e.g. 2026
  int month;  // 1-12
  int day;    // 1-31
  int hour;   // 0-23
  int minute; // 0-59
  int second; // 0-59
};

// ---- Date helpers ----
static bool isLeapYear(int y) {
  // Gregorian leap year rule
  return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

static int daysInMonth(int y, int m) {
  static const int dim[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  if (m == 2) return isLeapYear(y) ? 29 : 28;
  return dim[m - 1];
}

// Day of week: 0=Sunday..6=Saturday (Sakamoto's algorithm)
static int dayOfWeek(int y, int m, int d) {
  static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (m < 3) y -= 1;
  int w = (y + y/4 - y/100 + y/400 + t[m-1] + d) % 7;
  return w; // 0=Sunday
}

static int lastSunday(int year, int month) {
  int lastDay = daysInMonth(year, month);
  int dow = dayOfWeek(year, month, lastDay); // 0=Sunday
  return lastDay - dow;
}

// ---- EU DST rule in UTC ----
// Starts: last Sunday in March at 01:00 UTC
// Ends:   last Sunday in October at 01:00 UTC
static bool isDST_EU_UTC(int year, int month, int day, int hourUTC) {
  if (month < 3 || month > 10) return false;
  if (month > 3 && month < 10) return true;

  int ls = lastSunday(year, month);

  if (month == 3) {
    if (day > ls) return true;
    if (day < ls) return false;
    return hourUTC >= 1;
  }

  // month == 10
  if (day < ls) return true;
  if (day > ls) return false;
  return hourUTC < 1;
}

// ---- Unix seconds -> UTC date/time ----
// Assumes unixSeconds is UTC seconds since 1970-01-01 00:00:00.
static DateTimeUTC unixToUTC(uint32_t unixSeconds) {
  DateTimeUTC dt{};

  uint32_t t = unixSeconds;
  dt.second = t % 60; t /= 60;
  dt.minute = t % 60; t /= 60;
  dt.hour   = t % 24; t /= 24;

  // Now t is days since 1970-01-01
  int y = 1970;

  // Jump ahead to 2026 if possible
  if (t >= 20454) {
	  t -= 20454;
	  y = 2026;
  }

  int sub = 0;
  while (true) {
    int daysInYear = isLeapYear(y) ? 366 : 365;
    if ((int)t >= daysInYear) {
      t -= daysInYear;
	  sub += daysInYear;
      y++;
    } else {
      break;
    }
  }
  dt.year = y;

  int m = 1;
  while (true) {
    int dim = daysInMonth(dt.year, m);
    if ((int)t >= dim) {
      t -= dim;
      m++;
    } else {
      break;
    }
  }
  dt.month = m;
  dt.day = (int)t + 1;

  return dt;
}

// ---- Public helpers you actually call ----

// Returns offset minutes for Central Europe (CET/CEST): 60 or 120
static int is_dst(uint32_t unixSecondsUTC) {
  DateTimeUTC utc = unixToUTC(unixSecondsUTC);
  return isDST_EU_UTC(utc.year, utc.month, utc.day, utc.hour);
}

