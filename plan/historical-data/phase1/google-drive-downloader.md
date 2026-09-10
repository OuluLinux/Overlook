# Task: Google Drive Downloader

## Goal
Create a Python script to download all files from the specified Google Drive directory: `https://drive.google.com/drive/folders/1IG_5SM3SLsxVeaDJlmL2qskex5EsTwjG`

## Details
- Use a library like `gdown` or `google-api-python-client`.
- The script should handle authentication if necessary or work with public links if the folder is public.
- Files should be saved in a local `data/` directory.
- `data/` directory should be added to `.gitignore`.

## Success Criteria
- Script successfully downloads files from the Google Drive folder.
- Data is stored locally in `data/`.
