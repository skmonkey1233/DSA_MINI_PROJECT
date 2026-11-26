# External datasets

These source datasets are used as reference data. They complement, but do not replace, the small hand-curated irrigation-threshold profiles in `data/`. Production and soil-health statistics should not be interpreted as real-time soil-moisture readings.

## Crop statistics

- **File:** `indianagri_facts.csv`
- **Source:** [IndianAgri open data](https://indianagri.com/data)
- **Direct download:** <https://indianagri.com/api/v1/facts.csv>
- **Licence:** CC BY 4.0
- **Retrieved:** 23 November 2026
- **Content:** India and state/UT crop production, area, yield, minimum-support-price, trade, rainfall, and related agricultural facts. The publisher records the originating government release, estimate round, and source URL for each fact.

## Soil-health summary

- **File:** `soil_health_2024_25_state_nutrient_summary.csv`
- **Source:** Ministry of Agriculture & Farmers Welfare, Soil Health Card dataset, via [India Data Portal](https://ckandev.indiadataportal.com/dataset/soil-health-card)
- **Licence:** Open Data Commons Attribution License
- **Retrieved:** 23 November 2026
- **Coverage:** 2024–25 nationwide state/UT-level nutrient summaries.
- **Method:** Each record aggregates the published `value` field by state/UT, nutrient type, nutrient name, and nutrient level. This keeps the project lightweight while retaining the latest available reporting year.
- **Full dataset:** <https://ckandev.indiadataportal.com/dataset/9f3010cc-1d5b-48ec-83f0-62d78238523c/resource/024cf507-4281-4c89-a40e-37b5add3a4df/download/soil-nutrient-analysis.csv> (about 1.1 GB; 2023–25).

## Optional Hugging Face dataset

- **Dataset:** [Gamestatue1/indian-crop-yield-prediction](https://huggingface.co/datasets/Gamestatue1/indian-crop-yield-prediction)
- **Licence:** MIT
- **Last modified by publisher:** 9 August 2026
- **Content:** 110,000 historical district-level crop-yield records with crop, state, district, yield, and text descriptions of soil/weather conditions.
- **Why it is not bundled:** The approximately 99 MB CSV is useful for a later machine-learning/yield-prediction extension, but it is not required for priority-based irrigation scheduling. It can be downloaded directly from <https://huggingface.co/datasets/Gamestatue1/indian-crop-yield-prediction/resolve/main/ICRISAT_prompt_completion.csv> when that phase begins.

## Attribution

Keep source attribution in any report or demonstration that uses these data. The original publisher and applicable licence govern each dataset.
