-- The shell over sqlite3.library against the host shell with the same options (make test-shell-volamos).
-- Everything here must print the same on both: no clocks, no randomness. Errors are one line each (the
-- test tells them from the rest by their start: AmigaOS has one output stream for both).
CREATE TABLE t(id INTEGER PRIMARY KEY, name TEXT, x REAL, n INTEGER, b BLOB);
INSERT INTO t VALUES(1, 'alpha', 1.5, 10, x'00ff10');
INSERT INTO t VALUES(2, 'beta', -0.25, -7, NULL);
INSERT INTO t VALUES(3, 'gamma "q"', 1e300, 922337203685477580, x'');
INSERT INTO t VALUES(4, 'δέλτα', 0.1, 0, zeroblob(3));
CREATE INDEX t_name ON t(name);
CREATE VIEW v AS SELECT name, x*2 AS x2 FROM t WHERE n >= 0;
.tables
.schema
.headers on
.mode list
SELECT * FROM t;
.mode csv
SELECT * FROM t;
.mode json
SELECT id, name, x, n FROM t;
.mode line
SELECT * FROM v;
.mode quote
SELECT * FROM t;
.mode insert t2
SELECT * FROM t;
.mode box
SELECT id, name, typeof(x), hex(b) FROM t ORDER BY name;
.mode table
SELECT 1.0/3, 2.0/3, 1e-7, 123456789012345678, -0.0, 1e308*10, -1e308*10, round(2.675, 2), 0.1+0.2;
SELECT printf('%.20f|%e|%g|%5.2f|%d|%x|%q|%w', 0.1, 12345.6789, 1e-5, 3.14159, 42, 255, 'it''s', 'a"b');
SELECT CAST('12.5e3' AS REAL), CAST('0x1F' AS INTEGER), CAST(3.99 AS INTEGER), CAST(-3.99 AS INTEGER), 9223372036854775807 + 1.0;
SELECT 9223372036854775807 + 1;
SELECT date('2024-02-28', '+1 day'), datetime('2000-01-01 12:34:56', '+90 minutes'), julianday('2024-03-01') - julianday('2024-02-01'),
       strftime('%Y-%m-%d %H:%M:%f %j %w', '2026-12-10 08:09:10.123'), unixepoch('1978-01-01');
SELECT json_object('a', 1, 'b', json_array(1.5, 'x', NULL)), json_extract('{"k":[1,2,{"z":3.25}]}', '$.k[2].z'),
       json_valid('{bad'), json_group_array(n) FROM t;
SELECT name, n, sum(n) OVER (ORDER BY id), rank() OVER (ORDER BY n DESC), lag(name) OVER (ORDER BY id) FROM t ORDER BY id;
WITH RECURSIVE fib(i, a, b) AS (SELECT 1, 0, 1 UNION ALL SELECT i+1, b, a+b FROM fib WHERE i < 90)
  SELECT i, a FROM fib WHERE i IN (1, 2, 50, 90);
SELECT avg(x), total(x), sum(n), min(name), max(name), count(b), group_concat(name, ';') FROM t;
SELECT upper('abc'), lower('ÀB'), length('δέλτα'), substr('hello', -3), instr('hello', 'l'), replace('aaa', 'a', 'bb'),
       trim('  x  '), quote(x'ab'), unicode('δ'), char(948, 65), length(randomblob(5));
SELECT abs(-5), abs(-2.5), round(-1.5), round(1234.5678, -2), round(1234.5678, 3);
SELECT 10 / 3, 10 % 3, 10.0 / 4, -7 / 2, 1 << 62, ~0, 5 & 3, 5 | 3, NULL IS NULL, 'a' < 'b', 2 BETWEEN 1 AND 3;
.mode list
.headers off
SELECT * FROM t WHERE name LIKE 'g%' OR name GLOB 'a*';
UPDATE t SET x = x * 2 WHERE id < 3;
DELETE FROM t WHERE id = 3;
SELECT id, x FROM t ORDER BY id;
SELECT * FROM nosuchtable;
SELECT json('{bad');
.dump
PRAGMA integrity_check;
SELECT 'end';
