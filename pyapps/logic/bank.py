"""
bank.py — what Logic's problems are about: the words, written by hand (2026-12-11). The shapes come from skills.py and
are checked by engine.py; here is only content whose truth a reader knows without looking it up, or needn't know.

  NONSENSE      made-up kinds of thing (Lewis Carroll's way): nothing to believe about them, so only the form is left
  THINGS, KINDS a small real world: fifteen things and the kinds each is. A sentence about two kinds is true here
                exactly when it is true outside (SKIP: the pairs where that would be arguable)
  IFS           if-then sentences, with what else could make the second part true
  ARGUMENTS     a claim and two reasons, for finding the conclusion
  NEEDS         pairs for necessary and sufficient, with the thing that shows a "no"
  FALLACIES, PASSAGES   eight bad moves, three short passages each
"""

NONSENSE = ["wugs", "toves", "blickets", "daxes", "zorfs", "glorps", "mimsies", "fendles", "snarks", "borogoves",
            "quibs", "plonks", "yarps", "norgs", "tibbles", "vooms"]

THINGS = {
    "a pet dog": ["dogs", "mammals", "animals", "pets"],
    "a stray dog": ["dogs", "mammals", "animals"],
    "a pet cat": ["cats", "mammals", "animals", "pets"],
    "a stray cat": ["cats", "mammals", "animals"],
    "a bat": ["mammals", "animals", "flying animals"],
    "a whale": ["mammals", "animals"],
    "a sparrow": ["birds", "animals", "flying animals"],
    "a penguin": ["birds", "animals"],
    "a pet parrot": ["birds", "animals", "flying animals", "pets"],
    "a goldfish": ["fish", "animals", "pets"],
    "a shark": ["fish", "animals"],
    "a bee": ["insects", "animals", "flying animals"],
    "an ant": ["insects", "animals"],
    "an oak": ["trees", "plants"],
    "a rose": ["plants"],
}
KINDS = ["dogs", "cats", "mammals", "birds", "fish", "insects", "animals", "pets", "flying animals", "trees", "plants"]
# pairs no sentence is made of: true in the small world but arguable outside it (flying fish, a pet tarantula, a
# house plant called a pet), or too plain to be worth saying (flying animals are animals)
SKIP = [{"fish", "flying animals"}, {"pets", "plants"}, {"pets", "trees"}, {"pets", "insects"}, {"flying animals", "animals"},
        {"pets", "animals"}]

# (p, q, not p, not q, what else could make q true): "If P, then Q."
IFS = [
    ("it is raining", "the street is wet", "it is not raining", "the street is not wet", "a street sweeper may have just gone by"),
    ("the alarm went off", "the dog barked", "the alarm did not go off", "the dog did not bark", "the dog also barks at the mail carrier"),
    ("the battery is dead", "the car will not start", "the battery is not dead", "the car will start", "an empty tank stops a car just as well"),
    ("she missed the bus", "she was late for work", "she did not miss the bus", "she was not late for work", "traffic can make anyone late"),
    ("the oven is on", "the kitchen is warm", "the oven is not on", "the kitchen is not warm", "a summer afternoon warms a kitchen too"),
    ("he has the flu", "he has a fever", "he does not have the flu", "he does not have a fever", "plenty of other illnesses bring a fever"),
    ("the power is out", "the lights are off", "the power is not out", "the lights are not off", "someone may simply have switched them off"),
    ("the lake is frozen", "it is cold outside", "the lake is not frozen", "it is not cold outside", "it can be cold long before a lake freezes"),
    ("the store is closed", "the door is locked", "the store is not closed", "the door is not locked", "a careful owner may lock up during lunch"),
    ("the plant got no water", "its leaves drooped", "the plant got water", "its leaves did not droop", "too much sun droops leaves as well"),
    ("the team won the final", "the town held a parade", "the team did not win the final", "the town did not hold a parade", "towns hold parades for holidays too"),
    ("the bridge is closed", "traffic is slow downtown", "the bridge is not closed", "traffic is not slow downtown", "a ball game lets out and slows everything"),
    ("the milk was left out", "the milk went sour", "the milk was not left out", "the milk did not go sour", "old milk sours in the fridge too"),
    ("the phone is on silent", "he missed the call", "the phone is not on silent", "he did not miss the call", "he may have been in the shower"),
]

# (the claim, a reason, another reason): each a clause that can start a sentence or follow a comma
ARGUMENTS = [
    ("we should leave now", "the bakery closes at five", "it is already half past four"),
    ("the meeting will run long", "there are nine items on the agenda", "the first one alone took an hour last time"),
    ("this bridge needs repairs", "its cables are rusting", "it was last inspected twenty years ago"),
    ("you should back up your photos", "phones get lost every day", "a lost photo cannot be bought again"),
    ("the cat is probably hungry", "her bowl has been empty since morning", "she keeps walking to the kitchen"),
    ("the library should stay open later", "most students have classes until six", "it is the only quiet place on campus"),
    ("the old oak has to come down", "its trunk is hollow", "it leans over the playground"),
    ("that restaurant is worth the drive", "the bread is baked every morning", "the cook has run the place for thirty years"),
    ("the experiment should be repeated", "the first run used only six mice", "two of the scales were never checked"),
    ("the town needs a second well", "the summers keep getting drier", "the old well ran low twice last year"),
    ("the trail is closed today", "last night's storm brought down trees", "the rangers have not cleared them yet"),
    ("he must have left in a hurry", "the lights are still on", "his coffee is sitting there half finished"),
    ("the bus will be crowded", "school lets out at three", "it is the only route that goes downtown"),
    ("that painting is not three hundred years old", "its canvas was woven by machine", "one of its paints was first sold in the 1930s"),
]

# (a, b, a guarantees b?, b guarantees a?, what shows a without b, what shows b without a): "Being a square is … for
# being a rectangle."
NEEDS = [
    ("being a square", "being a rectangle", True, False, "", "a door is a rectangle and not a square"),
    ("being a dog", "being a mammal", True, False, "", "a cat is a mammal and not a dog"),
    ("being a multiple of 4", "being an even number", True, False, "", "6 is even and not a multiple of 4"),
    ("being a mother", "being a parent", True, False, "", "a father is a parent and not a mother"),
    ("being a multiple of 10", "being a multiple of 5", True, False, "", "15 is a multiple of 5 and not of 10"),
    ("having a sister", "having a sibling", True, False, "", "someone with one brother has a sibling and no sister"),
    ("being a number above 5", "being a number above 3", True, False, "", "4 is above 3 and not above 5"),
    ("being a triangle", "being a shape with exactly three sides", True, True, "", ""),
    ("being an even number", "being a number that 2 divides", True, True, "", ""),
    ("today being Saturday", "tomorrow being Sunday", True, True, "", ""),
    ("being a multiple of 10", "being a whole number that ends in zero", True, True, "", ""),
    ("being a bird", "being able to fly", False, False, "a penguin is a bird that cannot fly", "a bat flies and is no bird"),
    ("being a mammal", "living on land", False, False, "a whale is a mammal that lives in the sea", "a lizard lives on land and is no mammal"),
    ("being an odd number", "being a multiple of 3", False, False, "5 is odd and not a multiple of 3", "6 is a multiple of 3 and not odd"),
    ("being tall", "being good at basketball", False, False, "plenty of tall people cannot dribble", "some great players are not tall"),
]

# id → (its name, what it is, what to do instead)
FALLACIES = {
    "person": ("Attacking the person", "It answers who is speaking, not what was said.", "Leave the speaker out of it and answer the reasons given."),
    "strawman": ("Straw man", "It knocks down a weaker claim than the one that was made.", "Answer what was actually said, in its strongest form."),
    "dilemma": ("False dilemma", "It offers two choices as if there were no others.", "Ask what other choices were left off the list."),
    "circle": ("Circular reasoning", "Its reason is the conclusion again, in other words.", "Ask for a reason that someone who doubts the claim could accept."),
    "crowd": ("Bandwagon", "It counts how many people believe a thing, as if that made it true.", "Ask what the many people's reasons are, and weigh those."),
    "hasty": ("Hasty generalization", "It jumps from a few cases to all of them.", "Ask how many cases there were, and how they were picked."),
    "cause": ("False cause", "One thing came after another, so it is blamed on it.", "Ask what else could explain it, and whether it happens without the supposed cause."),
    "slope": ("Slippery slope", "It claims one small step must lead to a disaster, with nothing to show each step follows.", "Ask for the evidence that each step really leads to the next."),
}

# (which fallacy, the passage, why it is that one)
PASSAGES = [
    ("person", "Dr. Lee says the bridge is unsafe. But Lee was fired from her last job, so there is no reason to close the bridge.",
     "Losing a job says nothing about the bridge's cables. Her measurements are what need answering."),
    ("person", "You say I should eat more vegetables? You had pizza three nights this week. I'm not taking that advice.",
     "The advice is good or bad whatever the adviser had for dinner."),
    ("person", "The mayor's plan for the buses can't be any good. He has never ridden a bus in his life.",
     "A plan stands or falls on its routes and its costs, not on who drew it up."),
    ("strawman", "Senator Ruiz wants to trim the navy's budget by two percent. So she would leave our coasts with no defense at all.",
     "A two percent trim is not no defense at all. The reply attacks a plan nobody proposed."),
    ("strawman", "My sister thinks we should eat out less often. Apparently she wants us to live on rice and water.",
     "Eating out less is a long way from rice and water. The easier claim is the one being mocked."),
    ("strawman", "Teachers who assign less homework are saying children should never have to work hard.",
     "Less homework is not no hard work. The teachers' real view is left unanswered."),
    ("dilemma", "Either we build the new stadium, or this town is finished. Nobody wants the town finished, so we build.",
     "A town has more futures than those two. The argument works only if you forget the others."),
    ("dilemma", "You can study medicine or you can waste your talent. You don't want to waste it, do you?",
     "There are a hundred ways to use a talent. Two are named and the rest are hidden."),
    ("dilemma", "If you're not with us on this vote, you're against the whole neighborhood.",
     "Someone can disagree with one vote and still care about the neighborhood."),
    ("circle", "This newspaper always tells the truth. I know because it says so on the front page, and it wouldn't lie.",
     "Trusting the front page already assumes the paper tells the truth, which was the question."),
    ("circle", "Free speech is good for society, because a society is better off when people can speak freely.",
     "The reason is the claim over again. Nothing new has been offered for it."),
    ("circle", "He is the best candidate because no one running is better than he is.",
     "Best and no one better are the same thing. We still don't know why."),
    ("crowd", "Ten million people have bought this diet book. A book that popular has to work.",
     "Sales count buyers, not results. Ten million people can buy a book that doesn't work."),
    ("crowd", "Everyone on our street thinks the new tower is ugly, so it is a badly designed building.",
     "A street's opinion is a fact about the street. The design has to be judged on the design."),
    ("crowd", "Most people believed the sun went around the earth. So many people couldn't all have been mistaken.",
     "They could, and they were. How many believed it never touched what the sky was doing."),
    ("hasty", "I met two people from that town and both were rude. People from there are just rude.",
     "Two people are not a town. Two more might have been the kindest you ever met."),
    ("hasty", "My grandfather smoked every day and lived to ninety-five. Smoking can't be that bad for you.",
     "One long life is one case. The question is what happens across thousands of smokers."),
    ("hasty", "The first three reviews I read were glowing. This must be the best phone ever made.",
     "Three reviews, and the first three at that, say little about all the phones and all the buyers."),
    ("cause", "I wore my green socks and we won. I'm wearing them to every game from now on.",
     "The win came after the socks, not from them. The other team never saw the socks."),
    ("cause", "Crime went down after the new mayor took office. Her being elected made the city safer.",
     "After is not because. Crime may have been falling already, here and in cities with other mayors."),
    ("cause", "Every time the rooster crows, the sun comes up. That bird is what brings the morning.",
     "The two arrive together every day, and one still doesn't make the other. Morning comes when the rooster is asleep."),
    ("slope", "If we let students redo one test, soon they'll redo every test, then nobody will study, and the school will be worthless.",
     "Each step is only announced. Nothing shows that one retest leads to the next thing, let alone the last."),
    ("slope", "Lend him your pen today and tomorrow he'll want your car, and by next month he'll be living in your house.",
     "A pen is a pen. No reason is given why lending one leads to the car or the house."),
    ("slope", "If the city bans cars on one street, it will ban them on every street, and then the shops will all close.",
     "One street is the proposal. The slide from it to every street and empty shops is asserted, not shown."),
]
