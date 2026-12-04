# POST script: strip any -Os left by the Arduino framework in the *_O3 environments.
Import("env")

_removed = []

for _name in ("CCFLAGS", "CXXFLAGS", "CFLAGS"):
    _flags = env.get(_name, [])
    _kept = []
    for _flag in _flags:
        if _flag == "-Os":
            _removed.append(_name)
        else:
            _kept.append(_flag)
    env.Replace(**{_name: _kept})

print("[sup_comp01] pio_strip_os: removed -Os from %s"
      % (",".join(_removed) if _removed else "nothing"))
