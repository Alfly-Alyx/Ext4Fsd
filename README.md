# Tests under Windows 10 and 11

1. Take the last version of this branch: other tasks use it as well.
2. `versions.txt`: the versions of the driver. `ONLY` in the workflow says which are built.
3. `plan.txt`: one line for each test (part, label, suite, version, argument). The
   matrix of the workflow says which parts run, and under which Windows.
4. Push. A run keeps the plan of its commit, so the next push does not disturb it. Before that, see if the parts of another task for the same version can go in the same run.
   Put `[skip ci]` in the message of a commit that must not start anything.

Do not make a new branch for a test: add a directory in `suites`.
