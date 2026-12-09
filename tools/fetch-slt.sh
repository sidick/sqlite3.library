#!/bin/sh
# Fetch the sqllogictest runner and a slice of its corpus (the whole corpus is 1.1 GB) into
# third_party/sqllogictest. Partial clone: only the files checked out are downloaded.
set -e
cd "$(dirname "$0")/.."
d=third_party/sqllogictest
[ -d $d/.git ] || git clone --quiet --filter=blob:none --sparse --depth 1 https://github.com/gregrahn/sqllogictest.git $d
cd $d
git sparse-checkout set --no-cone '/src/' '/test/select*.test' '/test/evidence/' \
  '/test/index/between/10/' '/test/index/in/10/' '/test/index/commute/10/' '/test/index/orderby/10/' \
  '/test/index/orderby_nosort/10/' '/test/index/view/10/' '/test/index/delete/10/' '/test/index/random/10/' \
  '/test/random/aggregates/' '/test/random/select/' '/test/random/expr/' '/test/random/groupby/'
echo "$(find test -name '*.test' | wc -l) scripts, $(du -sh test | cut -f1)"
