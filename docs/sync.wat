(module
  (import "env" "u" (memory $U 1 65536 shared))
  (import "env" "k" (memory $K 1 65536 shared))
  (func $word (param $u i32) (param $k i32) (param $s i32) (result i32)
    (local $uv i64) (local $sv i64) (local $kv i64)
    (local.set $uv (i64.load $U (local.get $u)))
    (local.set $sv (i64.load $K (local.get $s)))
    (if (i64.ne (local.get $uv) (local.get $sv))
      (then
        (i64.store $K (local.get $k) (local.get $uv))
        (i64.store $K (local.get $s) (local.get $uv))
        (return (i32.const 1))))
    (local.set $kv (i64.load $K (local.get $k)))
    (if (i64.ne (local.get $kv) (local.get $sv))
      (then
        (i64.store $U (local.get $u) (local.get $kv))
        (i64.store $K (local.get $s) (local.get $kv))
        (return (i32.const 1))))
    (i32.const 0))
  (func (export "sync") (param $u i32) (param $k i32) (param $s i32) (param $n i32) (result i32)
    (local $end i32) (local $changed i32)
    (local.set $end (i32.add (local.get $u) (local.get $n)))
    (block $done
      (loop $next
        (br_if $done (i32.ge_u (local.get $u) (local.get $end)))
        (if (i32.eqz (i32.and
              (i8x16.all_true (i8x16.eq (v128.load $U (local.get $u)) (v128.load $K (local.get $s))))
              (i8x16.all_true (i8x16.eq (v128.load $K (local.get $k)) (v128.load $K (local.get $s))))))
          (then
            (local.set $changed (i32.add (local.get $changed)
              (call $word (local.get $u) (local.get $k) (local.get $s))))
            (local.set $changed (i32.add (local.get $changed)
              (call $word (i32.add (local.get $u) (i32.const 8)) (i32.add (local.get $k) (i32.const 8)) (i32.add (local.get $s) (i32.const 8)))))))
        (local.set $u (i32.add (local.get $u) (i32.const 16)))
        (local.set $k (i32.add (local.get $k) (i32.const 16)))
        (local.set $s (i32.add (local.get $s) (i32.const 16)))
        (br $next)))
    (local.get $changed)))
