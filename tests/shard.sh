# Read by the scripts in this folder, from the repository root. CI runs them together with
# GoogleTest in several jobs, which have a different part of the tests: GTEST_TOTAL_SHARDS is
# the number of jobs, and GTEST_SHARD_INDEX the number of this one, from 0. What takes long and
# cannot be split by test gets a number, and so runs in exactly one job. Without the variables,
# everything runs. The first jobs get the short ones, as their part of GoogleTest takes longer.
#   0  tests/cli_test.sh and tests/z3_process_test.sh
#   1  tests/selfhost_test.sh: the output for programs, without:
#   2  tests/selfhost_test.sh: `dorothy check` of its modules
#   3  tests/compare_test.sh
#   4  tests/selfhost_test.sh: designs, contracts and commands
shards=${GTEST_TOTAL_SHARDS:-1}
shard=${GTEST_SHARD_INDEX:-0}
if [ -z "${GTEST_TOTAL_SHARDS-}" ]; then shard=0; fi
if ! [ "$shard" -ge 0 ] || ! [ "$shard" -lt "$shards" ]; then # or nothing would run in any job
    echo "$0: GTEST_SHARD_INDEX is '$shard', but GTEST_TOTAL_SHARDS is '$shards'" >&2
    exit 2
fi

# in_this_shard <number>
in_this_shard() { [ $(($1 % shards)) -eq "$shard" ]; }

# only_in_shard <number>: ends the script when it runs in another job.
only_in_shard() {
    in_this_shard "$1" && return
    echo "$0: runs in shard $(($1 % shards)) of $shards"
    exit 0
}
