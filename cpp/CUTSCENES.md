# Cutscenes and story scenes

This is a list of story scenes, transfur scenes and other long scripted events in
Changed-special that could be identified from the map data. Entries give the map
number and name (see [MAPS.md](MAPS.md)), the event and page in the map data,
and the scene or its first line of text.

How the references were found:

- Only events with a walk-up, action, player-touch or autorun page (triggers 1,
  2 and 3) and a long run of dialogue were considered.
- `event N, page M` is the 1-based event ID (`EVxxx`) and page order in the
  `.rvdata` file. A scene with several related pages (variants or branches)
  lists them together.
- Every page number was checked against the decoded commands. Text shown by
  pictures or scripts, and short one-line signs, are not listed.
- F1 -> Debug menu -> play event runs the first page that has dialogue, so it
  may pick a different page than a later page listed here. Use the debug
  teleport to reach the scene normally for the right page.

## Story and transfur scenes

| Map | Map name | Event / page | Scene |
| ---: | --- | --- | --- |
| 1 | Large Warehouse | event 5, page 4 | The second you step into the room, you are shoved into a transfur. "Unfortunately for you, the second you stepped..." |
| 1 | Large Warehouse | event 46, page 4 (also page 5) | Game-over message after a transformation: "You will experience many such ends on the journey ahead." |
| 2 | Room 1 | event 36, page 1 | Opening controls guide (fullscreen, movement, special keys). |
| 8 | On the Balcony | event 12, page 2 | A feline sneaks up on you while you look at the view. |
| 13 | Small Passage | event 15, page 1 | The mystery helper's decoy lets you get through. |
| 14 | Main Warehouse | event 2, pages 2-6 | Cat latex intro: cat notices the player, the save prompt (page 2), cat approaches (page 3), then the touch scene (page 6): move routes, transfur frames, map transfer and return to title. |
| 14 | Main Warehouse | event 416, page 2 | The cat catch setup: BGM stop, flash, tone, cat teleport (pairs with event 2's later pages). |
| 15 | Puro's Home | event 21, page 1 | Visiting Puro at home: "...Hey, human! Over here, come!" |
| 15 | Puro's Home | event 173, page 2 | Packing up and moving on: "...Right then, everything's packed and tidied up..." |
| 15 | Puro's Home | event 173, page 3 | Puro asks what you are drawing: "...Human? Are you drawing?" |
| 19 | Library Path | event 214, page 1 | You collapse after a long run of dangers. |
| 20 | Library | event 41, page 3 | Returning to the balcony and seeing something new. |
| 22 | Annex Library | event 30, page 3 | Waking up in a goo-covered body: "You open your lulling eyes." |
| 25 | Main Hall | event 45, page 3 | Puro tidying the hall: "...Gotta tidy up before the human comes back..." |
| 30 | Ventilation Shaft | event 50, page 2 | Something finds you while you look for a way out of the ducts. |
| 32 | Side Area | event 9, page 1 | The passage keeps narrowing: "...How is it still getting narrower!?" |
| 32 | Side Area | event 112, page 1 | Puro warns about sparks: "...Human! Watch out for the sparks!" |
| 33 | Small Secret Room | event 26, page 2 | Puro praises you for finding the hidden path. |
| 34 | Long Passage | event 113, page 1 | Walking onto the suspicious carpet: "You're so excited to find out the foot-feel..." |
| 34 | Long Passage | event 118, page 1 | Puro calling from below: "...Human? ..Down here!" |
| 35 | Great Maze | event 2, page 1 | A small creature hidden in the dark maze. |
| 35 | Great Maze | event 490, page 1 | Puro searching for you: "...Human? ...Are you there...?" |
| 37 | Small Room | event 33, page 1 | "...Gloop! ...Over here, I'm down here!" |
| 39 | Air Exchange Area | event 93, page 1 | "This place feels... off. Something... smells strange..." |
| 40 | White Latex Ground | event 6, page 1 | A room covered in white latex: "On the floor, the ceiling as well as every single wall..." |
| 41 | Save Me | event 44, page 1 | Puro finds you: "...Human? Are you there? ...Little one! That's enough!" |
| 43 | Ambush Room | event 50, page 1 | The trap springs: "Hi there. You just walked into a trap." |
| 43 | Ambush Room | event 50, pages 3 and 4 | Puro saves you: "Puro!? Puro..." (two longer versions of the scene). |
| 45 | Power Room | event 312, page 2 | Two voices talking while you are thought to be asleep: "Did you even hear a word I said..." |
| 47 | Water Corridor | event 258, page 2 | Something in the water: "...Human... My oh my." |
| 49 | Outer Rack | event 168, page 4 | Returning to the rack and the fully aware residents. |
| 51 | Seafood Pool | event 330, page 2 | Stomping through the water and falling forward: "You stomp forward through the water with force..." (the same scene is copied on several pool events). |
| 52 | Generator | event 52, page 2 | Generator display flickers and shuts down: "Power system shut down automatically..." |
| 53 | Branch Point | event 74, page 1 | "...H-Human, it's me... I'm here... Could you... Please give me..." |
| 53 | Branch Point | event 74, pages 2-5 | The "I trust you" branch and its long good ending dialogue. |
| 53 | Branch Point | event 74, page 6 | The other ending: "...You know the truth deep in your heart." |
| 57 | Holdout Battle | event 301, page 1 | The floor nails and the start of the holdout: "...So many floor nails!" |
| 57 | Holdout Battle | event 109, page 1 | The "heart" of the facility. |
| 57 | Holdout Battle | event 371, page 4 | The final choice: "Call to Puro" / "Accept your fate". |
| 62 | Research Area | event 4, page 1 | "...This place... It's so... Clean." |
| 64 | Doctor's Room | event 98, page 1 | The Doctor's coffee conversation: "Oh? Is my decaf café au lait..." |
| 67 | Short Interlude | event 21, page 2 | Puro helps hoist the goo off you. |
| 80 | Observation 1 | event 41, page 1 | The long Observation 1 scene: "What is this place? Ah." |
| 83 | Isolation Room | event 53, page 2 | The Doctor over the intercom and the laser trap: "Halt. Not a step further." |
| 83 | Isolation Room | events 22, 54, 56, 58, 59, 60 (final page) | Laser trap failure ending: "Escaped subject detected. Initiating goo beast transformation..." |
| 89 | Grand Corridor | event 211, page 5 | Same escaped-subject ending in the Grand Corridor. |
| 89 | Grand Corridor | event 212, page 2 | "Well. Since you're so stubborn..." |
| 89 | Grand Corridor | event 187, page 2 | "Don't try me again. It's only out of the kindness of my heart..." |
| 94 | Sniper Point | event 67, page 2 | "The bastard really just turned you loose. Disappointing as always." |
| 96 | The Fall | event 103, page 2 | After the fall: "Oh my. What a nasty fall, test subject." |
| 97 | Entrance | event 77, page 1 | "...Hey, human. Could you spare me a moment?" |
| 99 | Robot | event 25, page 1 | "To tell you the truth, I completely forgot this lump of metal..." |
| 99 | Robot | event 80, page 1 | "It seems your little friend finally noticed you went missing." |
| 100 | Zoo | event 224, page 1 (also event 218, page 1) | Long zoo dialogue: "What's wrong. Yearning for more banter?" |
| 100 | Zoo | event 175, page 1 | Greenhouse administrator question. |
| 101 | Battle Area | event 102, page 5 | The mechanical pump stops and the behemoth sinks. |
| 101 | Battle Area | event 124, page 2 | White goo squirming on the wooden floors. |
| 101 | Battle Area | event 179, page 3 | "I was away for but a second. And you took it upon yourself..." |
| 107 | Memory 4 | event 91, page 1 | Naming the goo beast "Eyes". |
| 123 | Exit Hall | event 9, page 2 | Ending narration (Chinese text): "…我们到了，这栋建筑的一楼大厅…" |
| 123 | Exit Hall | event 11, page 1 | Final choice and ending (Chinese text): "果然还是难以抉择…" |

## Scene-heavy maps

Several maps exist mainly for one scene or sequence rather than normal
exploration:

- **69-71, 107** (Memory 1-4): flashback scenes.
- **68, 79, 122, 124-135** (Game 01-15): mini-game rooms.
- **108-115** (Retro 1-8): retro mini-game rooms.
- **72-78, 121** (Extreme ...): the Extreme remix areas.
- **80, 104-106** (Observation 1-4): observation-room scenes.
- **98** (Archives): archive room that reuses dialogue pages from earlier maps.
- **117** (Old Recording) and **116** (Puzzle Game): recording and puzzle scenes.
- **123** (Exit Hall): the ending.

The common events 1-7 are the native achievement triggers, and common events
10-16 are the special-edition controls (slow motion, Ctrl skip, grid, action
guide, return to title, load latest save); they are not cutscenes.
