-- release: 0.3.1-alpha
-- content sha256: b608a32982eb09f48fef353fd919b19792d636abbf5d5b727414567d92c4e3c9
-- content sha256 (name form): 9be342bbb4b369e46856624fbcaa3cf5ded818db8ba9c4f2abe24e60bc234f5a
-- HB-0588: every shop buys back at 1999's half price. shops.buy_rate is per mille (0..1000) of an item's value;
-- the server pays value x buy_rate / 1000, times the remaining durability for gear, and halves goods again for a
-- traveler. All five shops sat at 1000 (full value); 500 restores the 1999 half sell-back.
-- Re-running converges: the update sets a fixed value.

UPDATE `shops` SET `buy_rate` = 500;
