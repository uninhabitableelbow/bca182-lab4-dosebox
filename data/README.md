# Board data

`tools/capture.py` writes recordings here (`raw/<session>/<LABEL>__<trial>.csv` + `.json`) and lists each
session in `sessions.csv` with its split (`train`, `test`, `trial` or `exclude`). The protocol is in
[../docs/data-collection.md](../docs/data-collection.md). Commit the CSV files: they are anonymised (motion,
light and proximity only, participants as codes), and the report's numbers can only be reproduced from them.
