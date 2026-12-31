# Login and user accounts

_Who may use the simulator on this PC, and who may host. Read before touching the login screen or session start._

Part of the project notes; the hard rules in the root [CLAUDE.md](../../CLAUDE.md) apply to everything here.

## Using it
1. First start on a PC: the login screen asks for the **first instructor** (name + password). There is no default password.
2. Instructor: LOG IN, then CONTINUE, or MANAGE USERS to add a user, set a new password or remove someone.
   MANAGE USERS is also on the log-in page once a user exists: type an instructor's name and password, then press it. A trainee is refused.
3. Trainee: LOG IN goes straight to the session list. The user's name is the name everybody sees in the crew console.
4. LOG OUT is on the login screen and at the top of the session list. A login lasts through map changes until then or until quitting.

| | Trainee | Instructor |
|---|---|---|
| Join a session | yes | yes |
| Host a session | no | yes |
| Add / remove users, set passwords | no | yes (not remove themselves) |

## How it works
- `UTSAccountSubsystem` (`Core/TSAccountSubsystem.*`): all rules. `UTSLoginWidget` / `UTSSessionBrowserWidget` only show them.
- `UTSSessionSubsystem::CheckAccount` refuses hosting and joining as well, so a button is not the only guard.
- The list: `Saved/Accounts/users.json`. Passwords are stored only as salted PBKDF2-SHA256 hashes (Windows BCrypt, 600,000 rounds). Names ignore case, at least 8 characters per password.
- An unreadable list blocks login; it is never treated as "no users yet". Repair it or restore a copy.
- `WBP_Login` is unchanged: C++ adds the extra fields to the column that holds `PlayerNameTextBox`, and relabels its two buttons per page.

## Limits
- **Each PC has its own list.** `AccountsFolder` can point several PCs at one shared folder (not tried yet).
- The host sees the name but does not verify the login of a PC that joins.
- Deleting `users.json` makes the PC ask for a first instructor again. It keeps honest users apart; it does not stop somebody with access to the files.
- Forgotten password: an instructor sets a new one. If every instructor forgot theirs, the list must be deleted.

## Working on the project
`DefaultGame.ini` `[/Script/Tank_Sim_V2.TSAccountSubsystem]`: `bRequireLogin=False` gives the old name box back, `AccountsFolder=` another folder.
For one run: `-ini:Game:[/Script/Tank_Sim_V2.TSAccountSubsystem]:bRequireLogin=False`. `-TSAccountsDir=<folder>` uses a throwaway list (not in Shipping).
Starting straight on a map (`WarZone?listen`, `TSAuto*`, Play in Editor there) needs no login; `TSHost` / `TSJoinFirst` do.

Test: `TankSim.Accounts.Users`.
