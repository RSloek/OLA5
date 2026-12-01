# Starter modtageren, så den lytter på port 8000 fra hele internettet
library(plumber)
pr_run(pr("modtager.R"), host = "0.0.0.0", port = 8000)
