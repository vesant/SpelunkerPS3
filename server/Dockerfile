# cross-platform container image for spelunkr ps3 local server
FROM python:3.12-slim

RUN apt-get update && \
    apt-get install -y --no-install-recommends ffmpeg fonts-dejavu-core && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY requirements.txt /app/requirements.txt
RUN pip install --no-cache-dir -r /app/requirements.txt

COPY app /app/app
COPY .env.example /app/.env.example

ENV SPELUNKR_HOST=0.0.0.0
ENV SPELUNKR_PORT=8787
ENV SPELUNKR_DISCOVERY_PORT=8787
ENV CACHE_DIR=/app/.cache

EXPOSE 8787/tcp
EXPOSE 8787/udp

CMD ["uvicorn", "app.main:app", "--host", "0.0.0.0", "--port", "8787"]
