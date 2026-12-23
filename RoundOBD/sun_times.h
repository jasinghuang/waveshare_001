#pragma once
#include <math.h>

// NOAA fractional-year model, 90.833-degree zenith; assumes an unobstructed horizon.
// https://gml.noaa.gov/grad/solcalc/solareqns.PDF
static bool calculateSunTimes(int year, int month, int day, double lat, double lon,
                              int utcOffset, int &rise, int &set) {
  const int cumulative[] = {0,31,59,90,120,151,181,212,243,273,304,334};
  bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  int doy = cumulative[month - 1] + day + (leap && month > 2);
  constexpr double rad = 0.0174532925199433;
  double g = 2 * 3.141592653589793 / (leap ? 366 : 365) * (doy - 1);
  double eq = 229.18 * (0.000075 + 0.001868*cos(g) - 0.032077*sin(g)
                       - 0.014615*cos(2*g) - 0.040849*sin(2*g));
  double dec = 0.006918 - 0.399912*cos(g) + 0.070257*sin(g)
               - 0.006758*cos(2*g) + 0.000907*sin(2*g)
               - 0.002697*cos(3*g) + 0.00148*sin(3*g);
  double c = cos(90.833*rad) / (cos(lat*rad)*cos(dec)) - tan(lat*rad)*tan(dec);
  if (c < -1 || c > 1) { rise = set = -1; return false; }
  double ha = acos(c) / rad;
  double noon = 720 - 4*lon - eq + utcOffset*60;
  rise = ((int)lround(noon - 4*ha) % 1440 + 1440) % 1440;
  set = ((int)lround(noon + 4*ha) % 1440 + 1440) % 1440;
  return true;
}
