# Resource loading profiling

Enable per-resource load timings and logs in `game.project`:

```ini
[resource]
profile = 1
```

Each completed or failed load reports its path, total time, preload, read, create,
post-create, queue and wait times at INFO level. Pending post-create calls accumulate
into one record. Cache hits do not produce loading records.

Completed initial-load timings are also retained in each loaded resource's
descriptor. Open the resource profiler, click **Capture**, then **Show load times**
to reveal sortable **Load**, **Preload**, **Read**, and **Create** columns in
milliseconds. Showing the columns sorts by total load time, with bars showing each
total relative to the slowest visible resource. Click **Hide load times** to return
to the compact table; the timing columns are hidden by default.
An em dash means that profiling was disabled or the initial load has not completed.

Timing storage is embedded in the resource and loader structures, so it is also
allocated when `resource.profile=0`. On arm64, each resource descriptor grows from
56 to 88 bytes: 32 KiB extra at the default capacity of 1,024 resources. Each
preloader gains 56 KiB in its request array, and each pending post-create entry
grows by 96 bytes (12 KiB at the initial capacity of 128 entries). This avoids
separate allocations for timing state. Profiling clock reads and timing logs are skipped
while disabled.

Timings remain unchanged on cache hits and hot reloads, and disappear when the
resource is unloaded. Callback times include nested dependency loads, so totals
across resources must not be added together. Capturing the table does not enable
profiling retroactively; launch with `resource.profile=1` to measure startup loads.


# Profile property peak report

Enable peak counter tracking in `game.project`:

```ini
[profiler]
track_peak_counters = 1
```

This setting is disabled by default. When enabled, engines that include the basic
profiler track the highest value reached by every numeric and boolean
`DM_PROPERTY_*` property. This includes release engines that opt into the profiler
through an app manifest; engines with the null profiler do not collect peaks.
Existing `DM_PROPERTY_SET_*`, `DM_PROPERTY_ADD_*`, and
`DM_PROPERTY_RESET` calls participate automatically, including properties
registered by extensions. Groups are omitted from the report.

Peaks are captured on each update, so a value that falls again before the end of
a frame is still included. Frame resets restore the current value to its declared
default without clearing its peak. Defaults are included even when a property
was never updated. Each enabled engine instance starts a reporting period from
the property defaults after loading its configuration, including after
`sys.reboot()`.

At shutdown or reboot, an enabled run reports its peaks using
`profiler.peak_counters_output`. The default, `file`, writes `profile.csv` and logs
only the report location. Select `console` to print the values without creating a
CSV file, or `both` to use both destinations. Console output works independently
of file creation, including in release engines, Android Logcat, and the browser
console. Known limits include their configuration key and a `/game.project` path
that the editor console can open. Jumping directly to a setting is not supported.
The CSV file is overwritten on each shutdown. Multiple editor instances use
`instance_<index>_profile.csv`, matching the log filename convention.
The CSV starts with the header
`property,peak,configured_limit,limit_setting,description`, followed by one row
per property. Known configuration limits use the loaded project settings,
including defaults written to `game.projectc` by the build and command-line
overrides. Both limit columns are empty for properties without a known
configuration limit, or if the setting is missing or invalid. Text containing
commas, quotes, or line breaks is quoted, with embedded quotes doubled. Floating
point values use decimal points regardless of locale, with 14 significant digits.

For example:

```csv
property,peak,configured_limit,limit_setting,description
Sprite,73,128,sprite.max_count,# components
SpriteVertexCount,438,,,# vertices
```

Configured limits are references, not necessarily caps on the reported peaks.
For example, `Sprite` aggregates enabled sprites across collections, while
`sprite.max_count` applies per collection. A collection's allocated capacity can
also be lower than the configured limit. Counters governed by scene resources or
multiple different settings, such as `GuiNodes` and `ParticlesAlive`, have empty
limit columns.

The engine tries these locations in order:

1. `project.log_dir`, when set.
2. The platform log directory (the working directory on desktop).
3. The application's support directory, as for `log.txt`.

With `profiler.track_peak_counters=0`, peak collection and reporting are skipped;
the on-screen and remote profiler counters continue to work normally.
The report is written independently of `project.write_log_file`. Its destination
is logged on success, and file failures are logged as warnings. Browser builds use
the platform's virtual filesystem for file output. All destinations require an
orderly shutdown to report.

Collection lives in `basic/profiler_basic.cpp`, which updates peaks under its
existing property lock. Its app finalizer takes a typed snapshot and calls the
private writer in `profiler_report.cpp` before releasing the run's peaks. The
snapshot remains available even if another profiler finalizes first. Report
formatting, file output, console output, and a hash table mapping known internal
property names to configuration settings live in `profiler_report.cpp`.

Tests: `test_profile` covers backend dispatch; `test_profiler_basic` covers peak
collection, defaults, resets, concurrency, and tracking toggles. Both
`test_profile_report` and `test_profile_report_release` link the regular profiler
and cover normal system exit, reboot, output destinations, CSV quoting, numeric
locale, configured limits, and overrides with null graphics.
