# SCons 4.11 / espressif32 verbose-printing workaround: the platform leaves
# BOARD_FLASH_MODE and BOARD_F_FLASH undefined, so SCons returns _Null and the
# elf2image action string raises TypeError. These are the board contract values.
Import("env")

env.Replace(BOARD_FLASH_MODE="qio", BOARD_F_FLASH="80000000L")

from SCons.Action import Action  # noqa: E402


def _sup_comp01_verbose_action(environment, act, actstr):
    return Action(act, actstr)


env.AddMethod(_sup_comp01_verbose_action, "VerboseAction")
