# PSP controls

The interface follows the Sony Internet Browser (NetFront): a title bar and
status bar while browsing, and a tool bar (address row on top, icon row at the
bottom) that opens with Triangle. The button layout follows the browser's own
help screen; Links-specific extras are listed after it.

| PSP control | Browser action |
|---|---|
| Analog stick | Move pointer |
| Cross | Click (drag while held); Enter in menus, lists and dialogs |
| Circle | Stop loading / interrupt the connection on the page; Enter / activate in the tool bar, menus and lists |
| Square (tap) | Escape: Back in the tool bar, menus and lists |
| Triangle | Display menu (tool bar); Options inside Bookmarks and History |
| L (tap) | Back (stops loading first if a page is loading) |
| R (tap) | Forward |
| Square (held) + Analog | Scroll the page up/down/left/right, wherever the cursor is; releasing Square after scrolling does nothing |
| Square (held) + D-pad | Scroll page: Up/Down page up/down, Left/Right sideways |
| Select | Address entry |
| Start | Toggle Danzeff keyboard |
| Danzeff Start | Commit typed input and close keyboard |
| D-pad Up / Down | Move focus or scroll one line; hold to repeat |
| D-pad Left / Right | Previous / next navigation key (`[` / `]`); hold to repeat |
| R + Up / Down | Page up / page down; hold to repeat |
| R + Left / Right | Left / right cursor key |
| R + Cross | Right mouse button (link menu) |
| L + Analog | Pan the zoomed view (no Back after panning) |
| L + Cross | Toggle zoom |
| Select + Square | Reset cookies |

There are no tabs in Links, so the Tab entries of the NetFront menus are
shown greyed out.

## Tool bar

Left / Right move between the icons, Up goes to the address row, Cross or Circle
opens the icon, Square or Triangle closes the tool bar (Square steps back out of
menus first).

File, Back, Forward, Reload (becomes Stop while loading), Home Page,
Bookmarks, History, Search, View, Tools, Help.

* File: Address Entry, Save Link Target, Save Image, Page Information,
  Display Certificate, Close Internet Browser.
* View: Text Size, Encoding, Display Mode (Normal / Full Screen).
* Tools: Settings, Delete Cookies, Delete Cache, Delete Authentication
  Information, Delete Input History, Display Connection Status.
* Search: Search the Web, Find on Page, Find Next.
* Bookmarks / History: Cross opens the entry, Triangle shows Options.
* Address Entry, Search and Find type into the address row; use the Danzeff
  keyboard (Start), Cross, Circle or Danzeff-Enter to confirm, Square to cancel.

The Danzeff keyboard graphics are loaded from `./graphics/`, relative to the
EBOOT working directory.
