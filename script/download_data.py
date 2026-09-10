import gdown
import os
import time

def get_folder_files(url):
    # This is a bit tricky with gdown for more than 50 files
    # But gdown.download_folder with --remaining-ok works in CLI
    # We can try to use the CLI's logic or just rely on it.
    # Given the previous failure, let's try to list them if possible.
    # Actually, the easiest way to be robust is to use the CLI with retries.
    pass

def download_robust(url, output_dir):
    if not os.path.exists(output_dir):
        os.makedirs(output_dir)
    
    # We'll use gdown CLI via os.system to leverage --remaining-ok and other flags
    # and we'll wrap it in a retry loop.
    
    gdown_path = os.path.expanduser("~/venv/bin/gdown")
    cmd = f"{gdown_path} --folder {url} -O {output_dir} --remaining-ok --continue"
    
    max_retries = 10
    for i in range(max_retries):
        print(f"Attempt {i+1}/{max_retries}...")
        ret = os.system(cmd)
        if ret == 0:
            print("Download successful or all files exist.")
            break
        else:
            print(f"Attempt {i+1} failed with return code {ret}. Retrying in 10 seconds...")
            time.sleep(10)

if __name__ == "__main__":
    folder_url = "https://drive.google.com/drive/folders/1IG_5SM3SLsxVeaDJlmL2qskex5EsTwjG"
    output_directory = "data"
    
    print(f"Downloading from {folder_url} to {output_directory}...")
    download_robust(folder_url, output_directory)
    print("Download process finished.")
