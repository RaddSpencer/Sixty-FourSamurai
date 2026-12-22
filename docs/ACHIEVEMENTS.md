# Achievements

Both games report achievements to [RecompLauncher](https://recomplauncher.com) through its Recomp Achievements library.
Without the launcher they are kept in `achievements.ini` / `achievements_sams64_2.ini` next to the games and shown as a
message on the screen.

The launcher needs a list for each game, made in its
[List Builder](https://recomplauncher.com/achievements/make) with these event names. The two games are separate
entries of the pack: `ss64` and `wr` in `recomplauncher.json`.

| Event, Samurai Shodown 64 | Event, Warriors Rage | Earned by |
| --- | --- | --- |
| `ss64_clear_haohmaru` | `wr_clear_haohmaru` | Beating the final boss as Haohmaru |
| `ss64_clear_nakoruru` | `wr_clear_nakoruru` | ... as Nakoruru |
| `ss64_clear_genjuro` | `wr_clear_genjuro` | ... as Kibagami Genjuro |
| `ss64_clear_ukyo` | `wr_clear_ukyo` | ... as Tachibana Ukyo |
| `ss64_clear_galford` | `wr_clear_galford` | ... as Galford |
| `ss64_clear_hanzo` | `wr_clear_hanzo` | ... as Hattori Hanzo |
| `ss64_clear_kazuki` | `wr_clear_kazuki` | ... as Kazama Kazuki |
| `ss64_clear_sogetsu` | `wr_clear_sogetsu` | ... as Kazama Sogetsu |
| `ss64_clear_hanma` | `wr_clear_hanma` | ... as Yagyu Hanma |
| `ss64_clear_shiki` | `wr_clear_shiki` | ... as Shiki |
| `ss64_clear_rimururu` | `wr_clear_rimururu` | ... as Rimururu |
| `ss64_clear_deku` | | ... as Deku |
| `ss64_clear_dekuina` | | ... as Dekuina |
| | `wr_clear_asura` | ... as Asura |
| | `wr_clear_taizan` | ... as Morozumi Taizan |
| `ss64_gandara` | `wr_gandara` | Winning a match against Gandara |
| `ss64_double_perfect` | `wr_double_perfect` | Winning a match against the computer with no round lost and no damage taken in any |
| `ss64_final_no_loss` | `wr_final_no_loss` | Beating the final boss, Yuga, without losing a round to him |

Rules:

- Slash and Bust count as the same character. Continues are allowed for clearing the game. For the final boss, a round
  lost before a continue still counts as lost.
- Only the one-player game against the computer counts: not versus, training or online play.
- A game in which a practice option, a boss pick or the developers' tools were used doesn't count. The next game does.

## How Gandara appears

Read from the games' own code; both agree with what players report.

- **Samurai Shodown 64:** he steps in between rounds when you are one round from winning. Match 3: the round clock at 55
  or less, and a quick enough total time (the limit is partly random). Match 4: 30 or less, and the same. Match 5: both
  sides one round from winning, 55 or less, and a slow total time. Match 8: the clock at 56 or 57 exactly.
- **Warriors Rage:** once per game, when the rounds are 1-1. Match 3 within 36 seconds, match 4 within 32, match 5
  within 28, match 6 at any time.
