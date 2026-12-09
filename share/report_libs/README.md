# Report libraries

Bob embeds these styles and scripts in the build and bundle reports so each
report can open as one standalone HTML file.

The Bootstrap stylesheet omits the unused Glyphicons font and icon definitions.
D3 and Dimple render the chart and directory tree. DataTables 3.1.6 supplies
the resource table and includes local guards for prototype keys in its
`assignDeepObjects` and `escapeObject` utilities.
[DataTables release files](https://cdn.datatables.net/3.1.6/)

After updating a library, regenerate the embedded block from the repository root.

```sh
python3 share/report_libs/inline_libraries.py --update
```

Use `--check` to verify the checked-in block. Running the script without
arguments prints the styles and scripts to standard output.

The time profiling report is maintained in its own repository.
[Build-time report sources](https://github.com/defold/build-time-report)
