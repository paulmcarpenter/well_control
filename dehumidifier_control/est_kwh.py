#! /usr/bin/env python3.14
import os
import re
import pandas as pd # Use source dotprofile if venv not loaded

use_colours = True

def blue(s):
	return '\033[1;34m' + s + '\033[0;m'  if use_colours else s

def green(s):
    return '\033[1;32m' + s + '\033[0;m'  if use_colours else s

fan_kW = 0.01
dehum_kW = 0.3
euro_per_kWh = 0.15

pd.set_option("display.float_format", "{:.2f}".format)

results = {}

# Collect the results
hostnames = ['bunker', 'shed', 'staircase', 'bathroom']

for hostname in hostnames:

    def get_files(formats, prefix):
        d = os.listdir(prefix)
        fmt = formats[0]
        for f in d:
            if re.match(f'^{fmt}$', f):
                path = f'{prefix}/{f}'
                if len(formats) == 1:
                    yield path
                else:
                    for result in get_files(formats[1:], path):
                        yield result


    logpath = f'logs/{hostname}'

    files = list(get_files(('20[0-9][0-9]', '[0-1][0-9]', '[0-3][0-9]\\.CSV'), logpath))

    files.sort()

    rows = []
    for file in files:
        # print(file)
        try:
            df = pd.read_csv(file)
            m = re.match(f'^{logpath}/(20[0-9][0-9])/([0-1][0-9])/([0-3][0-9])\\.CSV$', file)
            if m and "on_fan" in df.columns and "on_dehumidifier" in df.columns:
                # Some old files don't have all the columns
                year = int(m.group(1))
                month = int(m.group(2))
                day = int(m.group(3))

                # Create a datetime column
                df = df.rename(columns={"min":"minute","sec":"second"})
                df["timestamp"] = pd.to_datetime(df[["year","month","day","hour","minute","second"]])

                # Sort just in case
                df = df.sort_values("timestamp")

                # Compute time difference between consecutive rows (in seconds)
                df["dt"] = df["timestamp"].diff().dt.total_seconds()

                # For the first row, dt will be NaN → set to 0
                df["dt"] = df["dt"].fillna(0)

                # print(df)

                # Keep only rows where fan is ON
                fan_on_time_s = df.loc[df["on_fan"].shift(fill_value=0) != 0, "dt"].sum()
                dehumidifier_on_time_s = df.loc[df["on_dehumidifier"].shift(fill_value=0) != 0, "dt"].sum()

                fan_on_time = fan_on_time_s / 3600.0
                dehumidifier_on_time = dehumidifier_on_time_s / 3600.0
                
                # print(f'fan_on {fan_on_time} hours;  dehumidifier_on {dehumidifier_on_time} hours')
                rows.append({"date": f"{year}-{month}-{day}", "fan_on_h" : fan_on_time, "dehum_on_h" : dehumidifier_on_time})
        except pd.errors.ParserError:
            pass # Some old files are broken

    result = pd.DataFrame(rows)
    result["date"] = pd.to_datetime(result["date"])
    result.set_index("date")
    result["kWh"] = result["fan_on_h"] * fan_kW + result["dehum_on_h"] * dehum_kW
    result["cost"] = result["kWh"] * euro_per_kWh
    results[hostname] = result

print()
print(blue(f'==== Daily ===='))

for hostname in hostnames:

    print()
    print(green(f'=== {hostname} ==='))
    #print()

    print(results[hostname].to_string(index=False))

print()
print(blue(f'==== Monthly ===='))

for hostname in hostnames:
    print()
    print(green(f'=== {hostname} ==='))
    #print()
    result = results[hostname]
    monthly = (
            result
            .groupby(result["date"].dt.to_period("M"))["kWh"]
            .sum()
            .reset_index()
            .rename(columns={"date":"month"})
    )
    monthly["cost"] = monthly["kWh"] * euro_per_kWh

    print(monthly.to_string(index=False))

print()
print(blue(f'==== Yearly ===='))

for hostname in hostnames:
    print()
    print(green(f'=== {hostname} ==='))
    #print()
    result = results[hostname]
    yearly = (
            result
            .groupby(result["date"].dt.to_period("Y"))["kWh"]
            .sum()
            .reset_index()
            .rename(columns={"date":"year"})
    )
    yearly["cost"] = yearly["kWh"] * euro_per_kWh

    print(yearly.to_string(index=False))



