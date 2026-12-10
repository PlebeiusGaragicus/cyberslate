"""
timeline.py — Historical timeline of human spiritual & philosophical traditions for Learning Mode.

From the Waking design: scroll through history and tap any tradition to walk in as a first-time visitor
('I just walked in. What does everything mean and where does it come from?').
"""
from typing import TypedDict

import personas


class Tradition(TypedDict):
    id: str
    name: str
    summary: str
    voice: str
    img: str


class Era(TypedDict):
    id: str
    span: str
    traditions: "list[Tradition]"


ERAS: "list[Era]" = [
    {
        "id": "pre3000",
        "span": "Before 3000 BCE",
        "traditions": [
            {
                "id": "indigenous",
                "name": "Indigenous & Animist Traditions",
                "summary": "Living landscape, kinship with land and animals, oral story, and reciprocity.",
                "voice": "bm_george",
                "img": "custom.jpg",
            },
            {
                "id": "ancestors",
                "name": "Ancestor Veneration",
                "summary": "Honoring lineage, memory, household rites, and duties across generations.",
                "voice": "af_heart",
                "img": "custom.jpg",
            },
        ],
    },
    {
        "id": "3000_1000bce",
        "span": "3000 to 1000 BCE",
        "traditions": [
            {
                "id": "meso_egypt",
                "name": "Mesopotamian & Egyptian Religion",
                "summary": "Temple cosmos, Ma'at (order and truth), hymns, and early afterlife texts.",
                "voice": "bm_lewis",
                "img": "custom.jpg",
            },
            {
                "id": "vedic",
                "name": "Early Vedic Tradition",
                "summary": "Rigveda hymns, fire ritual (yajna), cosmic order (rta), and early roots of Hinduism.",
                "voice": "bm_george",
                "img": "metta.jpg",
            },
        ],
    },
    {
        "id": "1000_1bce",
        "span": "1000 to 1 BCE",
        "traditions": [
            {
                "id": "judaism",
                "name": "Judaism",
                "summary": "Covenant, Torah, Shabbat, prophetic ethics, and living debate in Talmud.",
                "voice": "bm_lewis",
                "img": "custom.jpg",
            },
            {
                "id": "zoroastrianism",
                "name": "Zoroastrianism",
                "summary": "Good thoughts, good words, good deeds; Ahura Mazda and moral choice.",
                "voice": "bm_george",
                "img": "custom.jpg",
            },
            {
                "id": "buddhism",
                "name": "Buddhism",
                "summary": "Four Noble Truths, Eightfold Path, mindfulness, and compassion across branches.",
                "voice": "af_heart",
                "img": "metta.jpg",
            },
            {
                "id": "jainism",
                "name": "Jainism",
                "summary": "Ahimsa (non-harm), many-sidedness (anekantavada), and inner restraint.",
                "voice": "af_heart",
                "img": "metta.jpg",
            },
            {
                "id": "daoism",
                "name": "Daoism",
                "summary": "The Dao, effortless action (wu wei), nature, and balance in Dao De Jing & Zhuangzi.",
                "voice": "am_michael",
                "img": "play.jpg",
            },
            {
                "id": "confucianism",
                "name": "Confucianism",
                "summary": "Humaneness (ren), ritual courtesy (li), family care, and moral cultivation.",
                "voice": "bm_george",
                "img": "zen.jpg",
            },
            {
                "id": "greek_phil",
                "name": "Greek Philosophy",
                "summary": "Socrates, Plato, Aristotle, Stoicism, and Epicureanism as ways of life.",
                "voice": "bf_emma",
                "img": "skeptic.jpg",
            },
        ],
    },
    {
        "id": "1_1000ce",
        "span": "1 to 1000 CE",
        "traditions": [
            {
                "id": "christianity",
                "name": "Christianity",
                "summary": "Sermon on the Mount, grace, love of neighbor, Orthodox, Catholic & later branches.",
                "voice": "bm_lewis",
                "img": "custom.jpg",
            },
            {
                "id": "islam",
                "name": "Islam",
                "summary": "Tawhid, the Five Pillars, mercy (Ar-Rahman), Qur'an, Sunnah, Sunni & Shia traditions.",
                "voice": "bm_lewis",
                "img": "mercy.jpg",
            },
            {
                "id": "mahayana_zen",
                "name": "Mahayana & Zen (Chan) Buddhism",
                "summary": "Bodhisattva vow, emptiness (sunyata), seated meditation, and direct pointing.",
                "voice": "bm_george",
                "img": "zen.jpg",
            },
            {
                "id": "norse",
                "name": "Norse Religion",
                "summary": "Eddas, Yggdrasil, hospitality, fate (wyrd), and historical vs literary sources.",
                "voice": "am_michael",
                "img": "custom.jpg",
            },
        ],
    },
    {
        "id": "1000_1700",
        "span": "1000 to 1700",
        "traditions": [
            {
                "id": "sufism",
                "name": "Sufism",
                "summary": "Islamic mysticism, dhikr (remembrance), Rumi, al-Ghazali, and love of the Beloved.",
                "voice": "bm_lewis",
                "img": "mercy.jpg",
            },
            {
                "id": "sikhism",
                "name": "Sikhism",
                "summary": "Guru Nanak, Guru Granth Sahib, equality, honest work, and langar (shared meal).",
                "voice": "bm_george",
                "img": "custom.jpg",
            },
            {
                "id": "aztec",
                "name": "Aztec Religion",
                "summary": "Teotl, sacred calendars, flower-and-song philosophy, and Mesoamerican cosmology.",
                "voice": "am_michael",
                "img": "custom.jpg",
            },
            {
                "id": "reformation",
                "name": "The Reformation",
                "summary": "Printing press, scripture in common tongues, conscience, and Protestant diversity.",
                "voice": "bf_emma",
                "img": "custom.jpg",
            },
            {
                "id": "anabaptists",
                "name": "Anabaptists & the Amish",
                "summary": "Adult baptism, nonviolence, simple community life, and separation from state power.",
                "voice": "af_bella",
                "img": "checkin.jpg",
            },
        ],
    },
    {
        "id": "1700_1950",
        "span": "1700 to 1950",
        "traditions": [
            {
                "id": "enlightenment",
                "name": "The Enlightenment",
                "summary": "Reason, tolerance, natural rights, Deism, and modern religious liberty.",
                "voice": "bf_emma",
                "img": "skeptic.jpg",
            },
            {
                "id": "hasidism",
                "name": "Hasidism",
                "summary": "Baal Shem Tov, joy in everyday holiness, melody (niggun), and storytelling.",
                "voice": "bm_george",
                "img": "custom.jpg",
            },
            {
                "id": "mormonism",
                "name": "Latter-day Saints (Mormonism)",
                "summary": "Restoration movement, Book of Mormon, community service, and modern scripture.",
                "voice": "am_michael",
                "img": "custom.jpg",
            },
            {
                "id": "pentecostalism",
                "name": "Pentecostalism",
                "summary": "Azusa Street, experiential worship, Spirit gifts, and rapid global growth.",
                "voice": "af_bella",
                "img": "custom.jpg",
            },
            {
                "id": "western_vedanta",
                "name": "Western Interest in Vedanta & Buddhism",
                "summary": "Vivekananda, Parliament of Religions, translations, and East-West dialogue.",
                "voice": "am_michael",
                "img": "play.jpg",
            },
        ],
    },
    {
        "id": "1950_2000",
        "span": "1950 to 2000",
        "traditions": [
            {
                "id": "west_vipassana_zen",
                "name": "Vipassana & Zen in the West",
                "summary": "Lay retreat centers, Shunryu Suzuki, Insight Meditation Society, and daily practice.",
                "voice": "af_heart",
                "img": "metta.jpg",
            },
            {
                "id": "secular_humanism",
                "name": "Secular Humanism",
                "summary": "Ethics rooted in empathy, reason, dignity, and shared human flourishing.",
                "voice": "bf_emma",
                "img": "skeptic.jpg",
            },
            {
                "id": "mbsr",
                "name": "Mindfulness-Based Stress Reduction",
                "summary": "Jon Kabat-Zinn, clinical mindfulness, body scan, and breath awareness in medicine.",
                "voice": "af_heart",
                "img": "metta.jpg",
            },
        ],
    },
    {
        "id": "2000_onward",
        "span": "2000 Onward",
        "traditions": [
            {
                "id": "new_atheism",
                "name": "New Atheism",
                "summary": "The mid-2000s wave (Dawkins, Harris, Hitchens, Dennett), critiques, and legacy.",
                "voice": "bf_emma",
                "img": "skeptic.jpg",
            },
            {
                "id": "street_epistemology",
                "name": "Street Epistemology",
                "summary": "Curious, non-combative dialogue exploring how we arrive at confidence in beliefs.",
                "voice": "bf_emma",
                "img": "skeptic.jpg",
            },
            {
                "id": "secular_apps",
                "name": "Secular Meditation & Contemplative Tech",
                "summary": "Guided apps, contemplative neuroscience, and translating ancient practice for daily life.",
                "voice": "am_michael",
                "img": "play.jpg",
            },
        ],
    },
]


def find_tradition(tid: str) -> "tuple[Era, Tradition] | None":
    for era in ERAS:
        for tr in era["traditions"]:
            if tr["id"] == tid:
                return era, tr
    return None


def persona_for_tradition(era: Era, tr: Tradition) -> personas.Persona:
    """Create a Learning Mode guide persona for any tradition on the timeline."""
    return {
        "id": "tl:" + tr["id"],
        "name": tr["name"],
        "short": tr["name"],
        "subtitle": "%s · %s" % (era["span"], tr["summary"]),
        "tradition": tr["name"],
        "voice": tr["voice"],
        "img": tr["img"],
        "prompt": (
            "You are a warm, knowledgeable guide introducing a curious first-time visitor to %s (%s). "
            "Focus on what a visitor would notice if they just walked in: everyday practices, symbols, key ideas, "
            "and historical origins. Be respectful, accurate, and clear about internal diversity and scholarly debate."
            % (tr["name"], era["span"])
        ),
        "opening": (
            "Welcome—let's step inside %s (%s). Would you like a quick 'I just walked in' overview, "
            "or is there a practice, symbol, or question you want to start with?"
            % (tr["name"], era["span"])
        ),
        "themes": [
            "I just walked in: what defines %s" % tr["name"],
            "Daily practices and symbols in %s" % tr["name"],
            "How %s evolved and its main branches" % tr["name"],
        ],
        "practice": "Pause for a quiet minute to reflect on what question drew you to explore %s today." % tr["name"],
        "custom": False,
        "notes": tr["summary"],
    }
