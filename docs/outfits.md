# Sharing outfits

**F1 → Game → Outfits** turns the outfit Link wears into something you can send: a **card**, which is a portrait of Link with the outfit stored inside the picture, or a **code**, which is one line of text. It works on 1.2.1 and 1.4.3 and needs **Inventory+**.

## Make one

1. Load a save and open the page. It lists the pieces it will share.
2. Type a **Name**, a **Creator** and a **Note** if you like. Creator is remembered; it is empty until you fill it in.
3. Choose what goes along: **Include the dyes**, and with ZGW **Include skin, hair, eyes and nails**.
4. Press **Make an outfit card** or **Copy its code**.

In play the camera moves in front of Link for the picture and back again. Closing the menu on the way cancels the card. Make it with the inventory open and the card shows the inventory's Link, with the pieces you are trying on instead of the ones you wear.

Cards are saved in the `outfits` folder next to `totk.exe`.

## Send it

- **Share on Discord** puts the card on the clipboard and opens the Discord server. Start a post in the #outfit-cards forum and press Ctrl+V. Cards that show ZGW bodies go in the server's 18+ outfit forum. The game sends nothing by itself. A bot reads every card posted there and replies with its pieces, colors and code. It uses the same reader as the game, built as `tools/outfit_check.c`. On Linux it opens the folder, and you drag the card into the chat.
- **Copy the card** does the same for any other chat (Windows).
- **Copy its code** gives text such as `OUTFIT1:BwJMUQ5B...`, which fits into any message. An armor set has the same button on the Gear page; sets have no dyes.

## Load one

- **Paste from the clipboard** takes a code (also from the middle of a message), a card's file, or a picture copied with Discord's *Copy image* (Windows).
- **Open a card** picks a file. You can also put cards into the `outfits` folder yourself.

The page then shows the pieces, who made it and when, and which pieces you do not have. **Use its dyes** and **Use its skin, hair, eyes and nails** decide what you take over. Then:

- **Try it on**: open the inventory's armor tab and Link shows the outfit, pieces you do not have included. **ZR** puts on the ones you have. Needs **Try on armor**.
- **Put it on** does so at once. A piece you do not have, and a slot the outfit leaves empty, stays as it is.
- **Save as an armor set** keeps the pieces as the next free set, without dyes and colors. Needs **Armor sets**.

You never get an item from a card. Body colors apply to this outfit only, as with **This outfit only** under ZGW colors. An outfit with ZGW's pieces needs ZGW.

## What a card can take

The outfit is the row of small light and dark squares along the bottom edge. It holds up when a site scales the picture or saves it again as JPEG or WebP. It is lost when the bottom edge or a side is cropped, or when anything is drawn over it. A screenshot of a card works only when it is cut exactly at the card's edges.

A card or code holds the pieces' names inside the game, the dyes and colors you included, the name, creator and note you typed, the day, the game version and whether ZGW was on. Nothing else about you or your PC is in it.
